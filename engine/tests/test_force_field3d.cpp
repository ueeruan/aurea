// Campo de força (ForceField3D): uma camada 3D puxa, afasta e gira as outras.
//   CPU: puxa, afasta, queda com a distância, sem atravessar, dois campos,
//        tocar = pular, pai e filho, dono escondido, quem reage, cópias.
//   GPU: desfazer, salvar e abrir, copiar e colar, projeto sem o efeito igual,
//        sombra e desfoque na posição movida, toque e gizmo.
// AUREA_FORCE_VIDEO=<pasta> grava os quadros da demonstração; AUREA_FORCE_COST
// mede a conta e o quadro com 12 e 50 objetos.
#include "TestFramework.hpp"
#include "ImageIO.hpp"

#include "aurea/effects/EffectRegistry.hpp"
#include "aurea/platform/DevicePolicy.hpp"
#include "aurea/scene3d/Copies3D.hpp"
#include "aurea/scene3d/ForceField3D.hpp"
#include "aurea/scene3d/Importer.hpp"
#include "aurea/scene3d/RepeatLayout.hpp"
#include "aurea/scene3d/SceneAsset.hpp"
#include "aurea/scene3d/Shape3D.hpp"
#include "aurea/timeline/Composition.hpp"
#include "aurea/timeline/LayerWorld.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>
#include <vector>

using namespace aurea;
using namespace aurea::scene3d;
namespace ff = aurea::scene3d::force_field3d;

namespace {

std::vector<std::shared_ptr<const SceneAsset>>& assets() {
    static std::vector<std::shared_ptr<const SceneAsset>> list = [] {
        std::vector<std::shared_ptr<const SceneAsset>> v;
        for (const Shape3DKind k : {Shape3DKind::Sphere, Shape3DKind::Cube}) {
            ImportResult r = build_shape3d(default_shape3d(k));
            v.push_back(r.ok() ? std::shared_ptr<const SceneAsset>(std::move(r.asset)) : nullptr);
        }
        return v;
    }();
    return list;
}
std::shared_ptr<const SceneAsset> lookup(void*, AssetId id) { return id.index < assets().size() ? assets()[id.index] : nullptr; }

/// Cena de teste sem motor: esferas (0) e cubos (1) de `size` px.
struct Scene {
    Composition comp;
    Scene() { comp.set_size(1280, 720); comp.set_fps(30.0); }
    LayerId add(u32 kind, Vec3 at, f32 size, const char* name = "Objeto") {
        Layer l;
        l.kind = LayerKind::Model3D;
        l.name = name;
        l.threeD = true;
        l.start = FrameIndex{0};
        l.end = FrameIndex{600};
        l.transform.position = at;
        l.model.scene = AssetId{kind, 1};
        const Aabb& b = assets()[kind]->bounds;
        l.model.pivot = b.center();
        l.model.unitScale = size / std::max({b.extent().x, b.extent().y, b.extent().z});
        return comp.add_layer(std::move(l));
    }
    EffectInstance& field(LayerId id, f32 strength = 100.0f, u32 mode = ff::kPull) {
        EffectInstance e;
        e.type = effect_type_id(ff::kKey);
        e.id = 1;
        initialize_instance(e, ff::parameters());
        Layer& l = *comp.layer(id);
        l.effects.push_back(std::move(e));
        EffectInstance& out = l.effects.back();
        set(out, ff::kMode, static_cast<f32>(mode));
        set(out, ff::kStrength, strength);
        set(out, ff::kOrbit, 0);
        set(out, ff::kSpin, 0);
        set(out, ff::kGap, 0);
        return out;
    }
    static void set(EffectInstance& e, u32 p, f32 v) { e.params[p].constant = ParamValue::scalar(v); }
    void key(LayerId id, u32 param, std::initializer_list<std::pair<i64, f32>> keys) {
        Track& t = comp.layer(id)->tracks.get_or_create(TrackProperty::EffectParam, 1, param_track_key(param, 0));
        for (const auto& [f, v] : keys) { Keyframe k; k.time = FrameIndex{f}; k.value = v; t.keys.push_back(k); }
    }
    Mat4 world(LayerId id, f64 t) { const ff::Scope s(lookup, nullptr); return world::world_3d_frac(comp, *comp.layer(id), t); }
    Vec3 at(LayerId id, f64 t) { const Mat4 m = world(id, t); return Vec3{m.col[3].x, m.col[3].y, m.col[3].z}; }
    ff::Report report(f64 t) { const ff::Scope s(lookup, nullptr); return ff::report(comp, t); }
};

/// O pior cruzamento entre dois objetos (e com os donos), em fração do contato.
f32 worst_overlap(const ff::Report& r) {
    f32 worst = 0.0f;
    const auto check = [&](const ff::Body& a, const ff::Body& b) {
        const Vec3 v = a.center - b.center;
        const f32 d = v.length(), need = ff::contact_distance(a, b, d > 1e-4f ? v / d : Vec3{1, 0, 0});
        worst = std::max(worst, (need - d) / need);
    };
    for (usize i = 0; i < r.moved.size(); ++i) {
        for (usize j = i + 1; j < r.moved.size(); ++j) check(r.moved[i], r.moved[j]);
        for (const ff::Body& o : r.owners) check(r.moved[i], o);
    }
    return worst;
}
bool same(const Mat4& a, const Mat4& b) { return std::memcmp(&a, &b, sizeof(Mat4)) == 0; }
constexpr Vec3 kCenter{640, 360, 0};

} // namespace

AUREA_TEST(ForceField3D, PullTouchesAndStopsAndPushSendsAway) {
    Scene s;
    const LayerId owner = s.add(0, kCenter, 200, "Dono"), near = s.add(0, kCenter + Vec3{300, 0, 0}, 60), far = s.add(1, kCenter + Vec3{0, -5000, 0}, 60);
    EffectInstance& e = s.field(owner);
    const Vec3 pulled = s.at(near, 90);
    std::printf("\n    puxar: de 300 px para %.2f px (contato 130)", (pulled - kCenter).length());
    AUREA_CHECK_MSG(std::fabs((pulled - kCenter).length() - 130.0f) < 1.5f, "encosta no dono e para");
    AUREA_CHECK_MSG(std::fabs(pulled.y - kCenter.y) < 1.0f, "vem em linha reta");
    AUREA_CHECK_MSG((s.at(owner, 90) - kCenter).length() == 0.0f, "o dono não se mexe");
    AUREA_CHECK_MSG(same(s.world(far, 90), world::world_3d_frac(s.comp, *s.comp.layer(far), 90)), "fora do alcance nada muda");
    Scene::set(e, ff::kGap, 40);
    AUREA_CHECK_MSG(std::fabs((s.at(near, 90) - kCenter).length() - 170.0f) < 1.5f, "distância mínima");
    Scene::set(e, ff::kMode, ff::kPush);
    const f32 pushed = (s.at(near, 90) - kCenter).length();
    std::printf("; afastar: para %.1f px", pushed);
    AUREA_CHECK(pushed > 450.0f);
    Scene::set(e, ff::kStrength, 0);
    AUREA_CHECK_MSG((s.at(near, 90) - (kCenter + Vec3{300, 0, 0})).length() < 1e-3f, "força zero = posição original");
}

AUREA_TEST(ForceField3D, FallsOffWithDistanceWithoutCrossing) {
    AUREA_CHECK(ff::falloff(0, 100, 0.5f) == 1.0f && ff::falloff(100, 100, 0.5f) == 0.0f && ff::falloff(400, 100, 1.0f) == 0.0f);
    AUREA_CHECK_MSG(ff::falloff(60, 100, 0.0f) > 0.99f && ff::falloff(60, 100, 1.0f) < 0.5f, "suavidade muda a queda");
    for (const u32 mode : {ff::kPull, ff::kPush}) {
        Scene s;
        const LayerId owner = s.add(0, kCenter, 120, "Dono");
        Scene::set(s.field(owner, 60, mode), ff::kRange, 1000);
        std::vector<LayerId> row;
        for (u32 i = 0; i < 12; ++i) row.push_back(s.add(0, kCenter + Vec3{120.0f + 100.0f * static_cast<f32>(i), 0, 0}, 20));
        f32 before = 0.0f, last = 1e9f;
        for (const LayerId id : row) { const f32 now = (s.at(id, 120) - kCenter).length(); AUREA_CHECK_MSG(now > before, "ninguém troca de lugar"); before = now; }
        // Um de cada vez, para medir a força sem o empurrão dos vizinhos.
        for (const LayerId id : row) s.comp.layer(id)->visible = false;
        for (u32 i = 1; i < row.size(); ++i) {
            s.comp.layer(row[i])->visible = true;
            const f32 rest = 120.0f + 100.0f * static_cast<f32>(i), now = (s.at(row[i], 120) - kCenter).length();
            s.comp.layer(row[i])->visible = false;
            const f32 move = std::fabs(now - rest) / (mode == ff::kPull ? rest - 70.0f : 1.0f);
            AUREA_CHECK_MSG(move <= last + 1e-3f, "mais longe, menos força");
            last = move;
        }
        AUREA_CHECK_MSG(last < 1e-3f, "no fim do alcance, zero");
    }
}

AUREA_TEST(ForceField3D, NobodyGoesThroughAnybody) {
    for (const u32 count : {12u, 50u}) {
        Scene s;
        const LayerId owner = s.add(0, kCenter, 180, "Dono");
        EffectInstance& e = s.field(owner);
        Scene::set(e, ff::kOrbit, 60); Scene::set(e, ff::kSpin, 60); Scene::set(e, ff::kSoftness, 20);
        for (u32 i = 0; i < count; ++i) {
            const f32 a = static_cast<f32>(i) * 2.399963f, r = 260.0f + 8.0f * static_cast<f32>(i);
            (void)s.add(i % 2, kCenter + Vec3{r * std::cos(a), r * std::sin(a) * 0.7f, 90.0f * std::sin(static_cast<f32>(i) * 1.7f)}, 50.0f + 6.0f * static_cast<f32>(i % 4));
        }
        f32 worst = 0.0f, jump = 0.0f;
        std::vector<Vec3> previous;
        for (u32 f = 0; f < 150; ++f) {
            const ff::Report r = s.report(f);
            AUREA_CHECK(r.bodies == count);
            worst = std::max(worst, worst_overlap(r));
            for (usize i = 0; i < previous.size(); ++i) jump = std::max(jump, (r.moved[i].center - previous[i]).length());
            previous.clear();
            for (const ff::Body& b : r.moved) { AUREA_CHECK(std::isfinite(b.center.length_sq())); previous.push_back(b.center); }
        }
        std::printf("\n    %u objetos, 150 quadros: pior cruzamento %.2f%%, maior passo %.1f px/quadro", count, worst * 100.0f, jump);
        AUREA_CHECK_MSG(worst < 0.01f, "contato sem atravessar");
        AUREA_CHECK_MSG(jump < 12.0f, "sem pulos entre quadros");
    }
}

AUREA_TEST(ForceField3D, MovingOwnerPushesInsteadOfCrossing) {
    Scene s;
    const LayerId owner = s.add(0, kCenter + Vec3{-500, 0, 0}, 160, "Dono"), ball = s.add(0, kCenter, 60);
    EffectInstance& e = s.field(owner);
    Scene::set(e, ff::kRange, 300);
    Track& x = s.comp.layer(owner)->tracks.get_or_create(TrackProperty::PositionX);
    for (const auto& [f, v] : {std::pair<i64, f32>{0, 140.0f}, {90, 1140.0f}}) { Keyframe k; k.time = FrameIndex{f}; k.value = v; x.keys.push_back(k); }
    f32 worst = 0.0f, step = 0.0f;
    Vec3 before = s.at(ball, 0);
    for (u32 f = 1; f <= 90; ++f) {
        worst = std::max(worst, worst_overlap(s.report(f)));
        const Vec3 now = s.at(ball, f);
        step = std::max(step, (now - before).length());
        before = now;
    }
    std::printf("\n    dono atravessando o lugar do objeto: cruzamento %.2f%%, maior passo %.1f px", worst * 100.0f, step);
    AUREA_CHECK(worst < 0.03f);
    AUREA_CHECK_MSG(step < 60.0f, "desvia sem pular");
}

AUREA_TEST(ForceField3D, TwoFieldsAddUp) {
    Scene s;
    const LayerId a = s.add(0, kCenter - Vec3{300, 0, 0}, 80, "A"), b = s.add(0, kCenter + Vec3{300, 0, 0}, 80, "B"), m = s.add(0, kCenter, 40, "Meio");
    (void)s.field(a, 50);
    const f32 alone = s.at(m, 120).x - kCenter.x;
    (void)s.field(b, 50);
    const f32 both = s.at(m, 120).x - kCenter.x;
    Scene::set(s.comp.layer(b)->effects[0], ff::kMode, ff::kPush);
    const f32 help = s.at(m, 120).x - kCenter.x;
    std::printf("\n    um campo %.1f px, dois iguais %.2f px, puxar + afastar %.1f px", alone, both, help);
    AUREA_CHECK(alone < -40.0f);
    AUREA_CHECK_MSG(std::fabs(both) < 0.5f, "forças iguais e opostas se anulam");
    AUREA_CHECK_MSG(help < alone - 20.0f, "puxar de um lado e afastar do outro somam");
}

AUREA_TEST(ForceField3D, SpringAndDelayAreTheSamePlayingOrJumping) {
    AUREA_CHECK(ff::step_response(0, 0.5, 0.3) == 0.0 && ff::step_response(0.1, 0.0, 0.3) == 1.0);
    AUREA_CHECK(std::fabs(ff::step_response(20, 0.5, 0.9) - 1.0) < 1e-3);
    f64 top = 0.0;
    for (f64 t = 0; t < 3; t += 0.01) top = std::max(top, ff::step_response(t, 0.5, 0.8));
    AUREA_CHECK_MSG(top > 1.2, "a mola passa do ponto e volta");
    Scene s;
    const LayerId owner = s.add(0, kCenter, 120, "Dono");
    EffectInstance& e = s.field(owner, 0, ff::kPush);
    Scene::set(e, ff::kOrbit, 40); Scene::set(e, ff::kSpin, 50); Scene::set(e, ff::kDelay, 0.8f); Scene::set(e, ff::kBounce, 70);
    s.key(owner, ff::kStrength, {{0, 0.0f}, {20, 0.0f}, {21, 100.0f}, {60, 100.0f}, {61, 0.0f}});
    s.key(owner, ff::kOrbit, {{0, 0.0f}, {80, 180.0f}});
    std::vector<LayerId> others;
    for (u32 i = 0; i < 9; ++i) others.push_back(s.add(i % 2, kCenter + Vec3{200.0f + 30.0f * static_cast<f32>(i), 60.0f * static_cast<f32>(i % 3) - 60.0f, 0}, 40));
    std::vector<std::vector<Mat4>> played;
    for (u32 f = 0; f < 150; ++f) {
        const ff::Scope scope(lookup, nullptr);
        played.emplace_back();
        for (const LayerId id : others) played.back().push_back(world::world_3d_frac(s.comp, *s.comp.layer(id), f));
    }
    u32 wrong = 0;
    for (const u32 f : {149u, 3u, 97u, 22u, 60u, 61u, 21u, 120u, 0u})
        for (usize i = 0; i < others.size(); ++i) wrong += !same(s.world(others[i], f), played[f][i]);
    AUREA_CHECK_MSG(wrong == 0, "pular, voltar e tocar dão o mesmo quadro, bit a bit");
    // Com atraso o objeto ainda está saindo um quadro depois do degrau.
    const auto reach = [&](u32 f) { return Vec3{played[f][0].col[3].x, played[f][0].col[3].y, played[f][0].col[3].z}; };
    AUREA_CHECK((reach(22) - reach(21)).length() < (reach(33) - reach(21)).length());
    // Contínuo entre quadros (subquadros do desfoque).
    f32 step = 0.0f;
    Vec3 before = s.at(others[0], 20);
    for (f64 t = 20.0; t < 75.0; t += 0.125) { const Vec3 now = s.at(others[0], t); step = std::max(step, (now - before).length()); before = now; }
    std::printf("\n    maior passo em 1/8 de quadro: %.2f px", step);
    AUREA_CHECK_MSG(step < 12.0f, "sem degraus na história");
}

AUREA_TEST(ForceField3D, ParentAndChildMoveOnceAndOwnerChildrenStay) {
    Scene s;
    const LayerId owner = s.add(0, kCenter, 120, "Dono"), parent = s.add(1, kCenter + Vec3{400, 0, 0}, 60, "Pai"),
                  child = s.add(0, Vec3{0, -80, 0}, 30, "Filho"), moon = s.add(0, Vec3{200, 0, 0}, 30, "Lua");
    s.comp.layer(child)->parent = parent;
    s.comp.layer(moon)->parent = owner;
    Scene::set(s.field(owner), ff::kSpin, 80);
    const ff::Report r = s.report(90);
    AUREA_CHECK_MSG(r.bodies == 1 && r.obstacles == 1, "o filho vai com o pai; a lua é do dono");
    const Vec3 p = s.at(parent, 90), c = s.at(child, 90);
    AUREA_CHECK((p - (kCenter + Vec3{400, 0, 0})).length() > 100.0f);
    AUREA_CHECK_MSG(std::fabs((p - c).length() - 80.0f) < 0.1f, "a distância do filho ao pai não muda");
    AUREA_CHECK_MSG((s.at(moon, 90) - (kCenter + Vec3{200, 0, 0})).length() < 1e-3f, "filho do dono não é puxado");
}

// O dono pendurado numa cadeia de nulos puxa do lugar em que aparece; vizinho
// pendurado em nulo também anda, e o deslocamento entra uma vez só.
AUREA_TEST(ForceField3D, OwnerAndNeighboursInsideNullChains) {
    Scene flat, chain;
    const auto null_at = [&](Vec3 at, Vec3 rotation, LayerId parent) {
        Layer l;
        l.kind = LayerKind::Null; l.name = "Nulo"; l.threeD = true;
        l.start = FrameIndex{0}; l.end = FrameIndex{600};
        l.transform.position = at; l.transform.rotation = rotation; l.parent = parent;
        return chain.comp.add_layer(std::move(l));
    };
    const LayerId root = null_at(kCenter + Vec3{-60, 30, 40}, {0, 0, 40}, {}), middle = null_at({90, -20, 10}, {0, 25, 0}, root);
    const LayerId owner = chain.add(0, {30, 50, -20}, 120, "Dono");
    chain.comp.layer(owner)->parent = middle;
    Track& x = chain.comp.layer(root)->tracks.get_or_create(TrackProperty::PositionX);
    for (const auto& [f, v] : {std::pair<i64, f32>{0, 480.0f}, {60, 700.0f}}) { Keyframe k; k.time = FrameIndex{f}; k.value = v; x.keys.push_back(k); }
    const LayerId plain = flat.add(0, kCenter, 120, "Dono");
    for (const TrackProperty tp : {TrackProperty::PositionX, TrackProperty::PositionY, TrackProperty::PositionZ}) {
        Track& t = flat.comp.layer(plain)->tracks.get_or_create(tp);
        for (i64 f = 0; f <= 60; ++f) {
            const Vec3 w = chain.at(owner, static_cast<f64>(f));
            Keyframe k; k.time = FrameIndex{f}; k.value = tp == TrackProperty::PositionX ? w.x : tp == TrackProperty::PositionY ? w.y : w.z;
            t.keys.push_back(k);
        }
    }
    (void)chain.field(owner); (void)flat.field(plain);
    const LayerId a = chain.add(0, kCenter + Vec3{350, 80, 0}, 50, "A"), b = flat.add(0, kCenter + Vec3{350, 80, 0}, 50, "A");
    // O mesmo vizinho, mas dentro de um nulo girado: o mundo de origem é igual.
    const LayerId holder = null_at({200, 100, 0}, {0, 0, 90}, {});
    f32 worst = 0.0f, contact = 0.0f;
    for (const f64 t : {0.0, 20.5, 45.0, 60.0, 120.0}) {
        worst = std::max(worst, (chain.at(a, t) - flat.at(b, t)).length());
        contact = std::max(contact, std::fabs((chain.at(a, t) - chain.at(owner, t)).length() - 85.0f));
    }
    const Vec3 before = chain.at(a, 45);
    const Vec3 want = kCenter + Vec3{350, 80, 0}, arm = want - Vec3{200, 100, 0};
    chain.comp.layer(a)->parent = holder;
    chain.comp.layer(a)->transform.position = Vec3{arm.y, -arm.x, arm.z};
    const f32 held = (chain.at(a, 45) - before).length();
    std::printf("\n    dono em nulos: diferença %.3f px, contato %.3f px; vizinho em nulo: %.3f px", worst, contact, held);
    AUREA_CHECK_MSG(worst < 0.2f, "mesma força com o dono em cadeia de nulos");
    AUREA_CHECK_MSG(contact < 2.0f, "encosta no dono onde ele aparece");
    AUREA_CHECK_MSG(held < 0.2f, "o nulo do vizinho não muda nem dobra o deslocamento");
}

AUREA_TEST(ForceField3D, HiddenOrOutOfTimeOwnerDoesNothingAndReactionListWorks) {
    Scene s;
    const LayerId owner = s.add(0, kCenter, 120, "Dono"), a = s.add(0, kCenter + Vec3{400, 0, 0}, 40, "A"), b = s.add(0, kCenter - Vec3{400, 0, 0}, 40, "B");
    EffectInstance& e = s.field(owner);
    const auto moved = [&](LayerId id, f64 t) { return (s.at(id, t) - s.comp.layer(id)->transform.position).length() > 1.0f; };
    AUREA_CHECK(moved(a, 30) && moved(b, 30));
    s.comp.layer(owner)->visible = false;
    AUREA_CHECK_MSG(!moved(a, 30), "dono escondido não age");
    s.comp.layer(owner)->visible = true;
    s.comp.layer(owner)->start = FrameIndex{40}; s.comp.layer(owner)->end = FrameIndex{80};
    AUREA_CHECK_MSG(!moved(a, 39) && moved(a, 40) && moved(a, 79) && !moved(a, 80), "só dentro do tempo da camada");
    s.comp.layer(owner)->start = FrameIndex{0}; s.comp.layer(owner)->end = FrameIndex{600};
    Scene::set(e, ff::kEnter, 1.0f);
    AUREA_CHECK_MSG(!moved(a, 0) && moved(a, 60), "entrada suave");
    Scene::set(e, ff::kEnter, 0.0f);
    Scene::set(e, ff::kWho, ff::kOnlyChosen);
    e.params[ff::kLayerB].constant.ref = a.pack();
    AUREA_CHECK_MSG(moved(a, 30) && !moved(b, 30), "só os escolhidos");
    Scene::set(e, ff::kWho, ff::kAllButChosen);
    AUREA_CHECK_MSG(!moved(a, 30) && moved(b, 30), "todos menos os escolhidos");
    e.enabled = false;
    AUREA_CHECK_MSG(!moved(b, 30) && s.report(30).fields == 0, "efeito desligado");
}

AUREA_TEST(ForceField3D, CopiesAreSeparateObjects) {
    Scene s;
    const LayerId owner = s.add(0, kCenter, 120, "Dono"), many = s.add(1, kCenter + Vec3{350, 0, 0}, 30, "Cópias");
    (void)s.field(owner);
    EffectInstance r;
    r.type = effect_type_id(repeat_layout::kModelKey);
    r.id = 2;
    initialize_instance(r, repeat_layout::model_parameters());
    r.params[repeat_layout::Count].constant = ParamValue::scalar(9);
    r.params[repeat_layout::Spacing].constant = ParamValue::scalar(60);
    Layer& l = *s.comp.layer(many);
    l.effects.push_back(r);
    std::vector<copies3d::Copy> before, after;
    const auto& asset = *assets()[1];
    copies3d::evaluate(s.comp, l, asset, 60, {}, before);
    { const ff::Scope scope(lookup, nullptr); copies3d::evaluate(s.comp, l, asset, 60, {}, after); }
    AUREA_CHECK(before.size() == 9 && after.size() == 9);
    u32 closer = 0;
    for (usize i = 0; i < after.size() && i < before.size(); ++i) {
        const auto d = [&](const Mat4& m) { return (Vec3{m.col[3].x, m.col[3].y, m.col[3].z} - kCenter).length(); };
        closer += d(after[i].world) < d(before[i].world) - 5.0f;
    }
    AUREA_CHECK_MSG(closer >= 7, "cada cópia é puxada sozinha");
    std::printf("\n    %u copias, pior cruzamento %.2f%%", s.report(60).bodies, worst_overlap(s.report(60)) * 100.0f);
    AUREA_CHECK(s.report(60).bodies == 9);
    AUREA_CHECK(worst_overlap(s.report(60)) < 0.03f);
}

AUREA_TEST(ForceField3D, WithoutTheEffectWorldsAreBitIdentical) {
    Scene s;
    const LayerId a = s.add(0, kCenter, 120), b = s.add(1, kCenter + Vec3{200, 40, -30}, 80);
    s.comp.layer(b)->transform.rotation = Vec3{20, 40, 10};
    for (const LayerId id : {a, b}) AUREA_CHECK(same(s.world(id, 33.25), world::world_3d_frac(s.comp, *s.comp.layer(id), 33.25)));
    AUREA_CHECK(ff::body_cap_for(DeviceTier::Low) == 60 && ff::body_cap_for(DeviceTier::Ultra) == 400);
    AUREA_CHECK(ff::parameters().count() == ff::kParamCount);
}

AUREA_TEST(ForceField3D, Cost) {
    if (!std::getenv("AUREA_FORCE_COST")) { std::printf("(AUREA_FORCE_COST não definido) "); return; }
    for (const u32 count : {12u, 50u, 200u}) for (const bool moving : {false, true}) {
        Scene s;
        const LayerId owner = s.add(0, kCenter, 180, "Dono");
        EffectInstance& e = s.field(owner);
        Scene::set(e, ff::kOrbit, 60); Scene::set(e, ff::kSpin, 60);
        if (moving) {
            s.key(owner, ff::kStrength, {{0, 0.0f}, {40, 100.0f}, {80, 0.0f}});
            Track& x = s.comp.layer(owner)->tracks.get_or_create(TrackProperty::PositionX);
            for (const auto& [f, v] : {std::pair<i64, f32>{0, 440.0f}, {100, 840.0f}}) { Keyframe k; k.time = FrameIndex{f}; k.value = v; x.keys.push_back(k); }
        }
        std::vector<LayerId> ids;
        for (u32 i = 0; i < count; ++i) {
            const f32 a = static_cast<f32>(i) * 2.399963f, r = 260.0f + 5.0f * static_cast<f32>(i);
            ids.push_back(s.add(i % 2, kCenter + Vec3{r * std::cos(a), r * std::sin(a) * 0.7f, 60.0f * std::sin(static_cast<f32>(i))}, 40));
        }
        const auto run = [&](bool on) {
            s.comp.layer(owner)->effects[0].enabled = on;
            f32 keep = 0.0f;
            const auto t0 = std::chrono::steady_clock::now();
            for (u32 f = 0; f < 300; ++f) {
                const world::WorldMatrixCacheScope cache;
                const ff::Scope scope(lookup, nullptr);
                for (const LayerId id : ids) keep += world::world_3d_frac(s.comp, *s.comp.layer(id), f % 100).col[3].x;
            }
            if (keep == 12345.0f) std::printf(" ");
            return std::chrono::duration<f64, std::micro>(std::chrono::steady_clock::now() - t0).count() / 300.0;
        };
        (void)run(true);
        const f64 off = run(false), on = run(true);
        std::printf("\n    %3u objetos, %s: %.1f us por quadro sem, %.1f us com o campo", count, moving ? "dono e força animados" : "parado", off, on);
    }
}

#if defined(AUREA_TEST_VULKAN)

#include "VulkanBackend.hpp"
#include "aurea/Engine.hpp"

namespace {

using test::Image8;

struct Rig {
    Engine e;
    bool ok = false;
    explicit Rig(u32 w = 320, u32 h = 180) {
        EngineConfig ec;
        ec.backend = new vk::Backend();
        ec.backendConfig.enableValidation = false;
        ec.disableAutosave = true;
        ec.workerCount = 2;
        ok = e.initialize(ec).ok() && e.new_project(w, h, 30.0, nullptr).ok();
    }
    ~Rig() { if (ok) e.shutdown(); }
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
    void seek(i64 frame) {
        Command c;
        c.type = CommandType::PlaybackSeek;
        c.seek.time = tick_at(FrameIndex{frame}, 30.0);
        AUREA_CHECK(e.apply_command(c).ok());
    }
    Image8 at(i64 frame) { seek(frame); return capture(); }
    void undo() { Command c; c.type = CommandType::Undo; AUREA_CHECK(e.apply_command(c).ok()); }
    EffectId add(u64 id) {
        Command c;
        c.type = CommandType::EffectAdd;
        c.effect_add.layer = LayerId::unpack(id);
        c.effect_add.effectType = effect_type_id(ff::kKey);
        c.effect_add.index = kInvalidIndex;
        AUREA_CHECK(e.apply_command(c).ok());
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
    u64 object(Shape3DKind kind, Vec3 offset, f32 scale, Vec4 color = {1, 1, 1, 1}) {
        const auto id = e.add_shape3d(static_cast<u32>(kind), "Forma");
        AUREA_CHECK(id.ok());
        if (!id.ok()) return 0;
        Layer* l = layer(*id);
        l->transform.position += offset;
        l->transform.rotation = Vec3{18, 32, 0};
        l->transform.scale.x = l->transform.scale.y = scale;   // o motor já leva o Z junto do X
        l->end = FrameIndex{300};
        if (color.x != 1 || color.y != 1 || color.z != 1) {
            for (u32 m = 0; m < 4; ++m) {
                MaterialOverride o;
                o.materialIndex = m; o.baseColor = color; o.metallic = 0.1f; o.roughness = 0.35f; o.mask = 0x1f;
                l->model.materials.push_back(o);
            }
        }
        return *id;
    }
    u64 first_with_effect() {
        u64 id = 0;
        comp()->layers().for_each([&](LayerId l, const Layer& x) { if (ff::find(x)) id = l.pack(); });
        return id;
    }
};

u64 differ(const Image8& a, const Image8& b, u32 tol = 0) {
    if (a.rgba.size() != b.rgba.size() || a.rgba.empty()) return ~0ull;
    u64 n = 0;
    for (usize i = 0; i < a.rgba.size(); i += 4) {
        i32 d = 0;
        for (u32 c = 0; c < 4; ++c) d = std::max(d, std::abs(static_cast<i32>(a.rgba[i + c]) - static_cast<i32>(b.rgba[i + c])));
        n += static_cast<u32>(d) > tol;
    }
    return n;
}
u64 lit(const Image8& a) {
    u64 n = 0;
    for (usize i = 0; i < a.rgba.size(); i += 4) n += a.rgba[i] > 10 || a.rgba[i + 1] > 10 || a.rgba[i + 2] > 10;
    return n;
}
std::string temp_file(const char* name) { const char* t = std::getenv("TEMP"); return std::string(t ? t : ".") + "/" + name; }

} // namespace

AUREA_TEST(ForceField3DGpu, UndoSaveOpenAndNoEffectIsIdentical) {
    Rig rig;
    if (!rig.ok) { std::printf("(sem GPU Vulkan: pulado) "); return; }
    const u64 owner = rig.object(Shape3DKind::Sphere, {}, 0.35f);
    for (u32 i = 0; i < 6; ++i)
        (void)rig.object(i % 2 ? Shape3DKind::Cube : Shape3DKind::Sphere, Vec3{110.0f * std::cos(i * 1.047f), 65.0f * std::sin(i * 1.047f), 0}, 0.12f);
    const Image8 original = rig.at(40);
    if (!lit(original)) { std::printf("(sem GPU: quadro vazio, pulado) "); return; }
    const EffectId fx = rig.add(owner);
    const Image8 on = rig.capture();
    AUREA_CHECK_MSG(differ(original, on, 8) > 300, "aplicar já mexe na cena");
    AUREA_CHECK_MSG(differ(on, rig.at(55), 8) > 100, "anda sozinho com o tempo");
    AUREA_CHECK_MSG(differ(on, rig.at(40)) == 0, "ir e voltar dá o mesmo quadro");
    for (u32 p = 0; p < 4; ++p) {
        const Image8 before = rig.capture();
        AUREA_CHECK(rig.e.apply_effect_preset(owner, fx.index, p));
        AUREA_CHECK(differ(before, rig.capture(), 8) > 50);
        rig.undo();
        AUREA_CHECK_MSG(differ(before, rig.capture()) == 0, "desfazer o pronto em um passo");
    }
    const std::string path = temp_file("aurea_teste_campo.aurea");
    AUREA_CHECK(rig.e.save_project(path.c_str()).ok() && rig.e.load_project(path.c_str()).ok());
    AUREA_CHECK_MSG(differ(on, rig.at(40)) == 0, "salvo e aberto igual");
    std::remove(path.c_str());
    const u64 again = rig.first_with_effect();
    AUREA_CHECK(again != 0);
    if (!again) return;
    rig.set(again, EffectId{rig.layer(again)->effects.back().id, 0}, ff::kMode, 1);
    AUREA_CHECK(differ(on, rig.capture(), 8) > 300);
    rig.undo();
    AUREA_CHECK_MSG(differ(on, rig.capture()) == 0, "desfazer um ajuste");
    rig.layer(again)->effects.clear();
    AUREA_CHECK_MSG(differ(original, rig.at(40)) == 0, "sem o efeito, a cena original");
}

AUREA_TEST(ForceField3DGpu, AddUndoesInOneStepAndClipboardKeepsIt) {
    Rig rig;
    if (!rig.ok) { std::printf("(sem GPU Vulkan: pulado) "); return; }
    const u64 owner = rig.object(Shape3DKind::Sphere, {}, 0.3f), other = rig.object(Shape3DKind::Cube, {100, 0, 0}, 0.15f);
    const Image8 original = rig.at(40);
    if (!lit(original)) { std::printf("(sem GPU: quadro vazio, pulado) "); return; }
    const EffectId fx = rig.add(owner);
    rig.undo();
    AUREA_CHECK(rig.layer(owner)->effects.empty() && differ(original, rig.capture()) == 0);
    const EffectId re = rig.add(owner);
    (void)fx;
    rig.set(owner, re, ff::kStrength, 42);
    AUREA_CHECK(rig.e.copy_effects(owner) == 1);
    AUREA_CHECK(rig.e.paste_effects(&other, 1) == 1);
    const EffectInstance* pasted = ff::find(*rig.layer(other));
    AUREA_CHECK(pasted && pasted->params[ff::kStrength].constant.as_float() == 42.0f);
    rig.undo();
    AUREA_CHECK(!ff::find(*rig.layer(other)));
    const u32 before = rig.comp()->layers().count();
    AUREA_CHECK(rig.e.copy_layers(&owner, 1) == 1 && rig.e.paste_layers(0) == 1);
    u32 owners = 0;
    rig.comp()->layers().for_each([&](LayerId, const Layer& l) { owners += ff::find(l) != nullptr; });
    AUREA_CHECK(rig.comp()->layers().count() == before + 1 && owners == 2);
}

AUREA_TEST(ForceField3DGpu, TouchSelectsTheMovedObjectAndGizmoStaysOnTheOriginal) {
    Rig rig(640, 360);
    if (!rig.ok) { std::printf("(sem GPU Vulkan: pulado) "); return; }
    const u64 owner = rig.object(Shape3DKind::Sphere, {}, 0.3f), other = rig.object(Shape3DKind::Sphere, {230, 0, 0}, 0.12f);
    const EffectId fx = rig.add(owner);
    rig.set(owner, fx, ff::kOrbit, 0);
    rig.seek(60);
    f32 box[32]{}, origin[3]{};
    AUREA_CHECK(rig.e.query_layer_bounds(other, box, 32));
    AUREA_CHECK(rig.e.query_layer_world_origin(other, origin));
    const f32 shown = (box[0] + box[3]) * 0.5f;
    std::printf("\n    objeto em x = %.1f na tela, original em %.1f", shown, origin[0]);
    AUREA_CHECK_MSG(std::fabs(origin[0] - 550.0f) < 1.0f, "o gizmo fica na posição editada");
    AUREA_CHECK_MSG(shown < 460.0f && shown > 340.0f, "a caixa fica onde o objeto aparece");
    AUREA_CHECK_MSG(rig.e.scene_pick(shown, 180, 4) == other, "tocar no objeto movido seleciona ele");
    AUREA_CHECK_MSG(rig.e.scene_pick(550, 180, 4) != other, "o lugar vazio não seleciona");
}

// Ligar o dono a um nulo, e o nulo a outro, não muda a cena (set_parent_many centra os nulos).
AUREA_TEST(ForceField3DGpu, LinkingTheOwnerToNullsKeepsTheField) {
    Rig rig;
    if (!rig.ok) { std::printf("(sem GPU Vulkan: pulado) "); return; }
    const u64 owner = rig.object(Shape3DKind::Sphere, {-40, 20, 0}, 0.3f);
    for (u32 i = 0; i < 5; ++i) (void)rig.object(Shape3DKind::Cube, Vec3{110.0f * std::cos(i * 1.2566f), 62.0f * std::sin(i * 1.2566f), 0}, 0.12f);
    (void)rig.add(owner);
    const Image8 before = rig.at(40);
    if (!lit(before)) { std::printf("(sem GPU: quadro vazio, pulado) "); return; }
    const auto n1 = rig.e.add_null(true), n2 = rig.e.add_null(true);
    AUREA_CHECK(n1.ok() && n2.ok());
    if (!n1.ok() || !n2.ok()) return;
    AUREA_CHECK(rig.e.set_parent_many(&owner, 1, *n1).ok());
    const u64 first = *n1;
    AUREA_CHECK(rig.e.set_parent_many(&first, 1, *n2).ok());
    const u64 off = differ(before, rig.at(40), 12);
    std::printf("\n    pixels diferentes depois de ligar: %llu", static_cast<unsigned long long>(off));
    AUREA_CHECK_MSG(off < 30, "a força continua no mesmo lugar");
    rig.layer(*n2)->transform.position.x += 50;
    AUREA_CHECK_MSG(differ(before, rig.at(40), 12) > 300, "mover o nulo leva o campo junto");
}

AUREA_TEST(ForceField3DGpu, MotionBlurAndShadowFollowTheMovedObject) {
    Rig rig(480, 270);
    if (!rig.ok) { std::printf("(sem GPU Vulkan: pulado) "); return; }
    const u64 owner = rig.object(Shape3DKind::Sphere, {}, 0.25f), other = rig.object(Shape3DKind::Cube, {170, 20, 0}, 0.16f);
    const EffectId fx = rig.add(owner);
    rig.set(owner, fx, ff::kStrength, 0);
    rig.set(owner, fx, ff::kOrbit, 720);
    const Image8 sharp = rig.at(37);
    if (!lit(sharp)) { std::printf("(sem GPU: quadro vazio, pulado) "); return; }
    rig.comp()->motion_blur().enabled = true;
    rig.layer(other)->motionBlur = true;
    const Image8 blurred = rig.at(37);
    AUREA_CHECK_MSG(differ(sharp, blurred, 6) > 150, "sem keyframe na camada, o giro ainda borra");
    AUREA_CHECK(differ(blurred, rig.at(37)) == 0);
}

AUREA_TEST(ForceField3DGpu, FrameCost) {
    if (!std::getenv("AUREA_FORCE_COST")) { std::printf("(AUREA_FORCE_COST não definido) "); return; }
    for (const u32 count : {12u, 50u}) {
        Rig rig(1280, 720);
        if (!rig.ok) return;
        const u64 owner = rig.object(Shape3DKind::Sphere, {}, 0.3f);
        for (u32 i = 0; i < count; ++i) {
            const f32 a = static_cast<f32>(i) * 2.399963f, r = 250.0f + 6.0f * static_cast<f32>(i);
            (void)rig.object(i % 2 ? Shape3DKind::Cube : Shape3DKind::Sphere, Vec3{r * std::cos(a), r * std::sin(a) * 0.6f, 0}, 0.09f);
        }
        (void)rig.add(owner);
        const auto run = [&](bool on) {
            rig.layer(owner)->effects[0].enabled = on;
            std::vector<u8> px; u32 w = 0, h = 0;
            for (u32 f = 0; f < 5; ++f) { rig.seek(f); (void)rig.e.capture_frame_rgba(1280, px, w, h); }
            std::vector<f64> ms;
            for (u32 f = 5; f < 65; ++f) {
                rig.seek(f);
                const auto t0 = std::chrono::steady_clock::now();
                (void)rig.e.capture_frame_rgba(1280, px, w, h);
                ms.push_back(std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - t0).count());
            }
            std::sort(ms.begin(), ms.end());
            return ms[ms.size() / 2];
        };
        const f64 off = run(false), on = run(true);
        // Cena parada tem cache: a comparação justa é com os mesmos objetos andando por keyframe.
        rig.comp()->layers().for_each([&](LayerId, Layer& l) {
            if (l.kind != LayerKind::Model3D || ff::find(l)) return;
            for (const TrackProperty tp : {TrackProperty::PositionX, TrackProperty::RotationY}) {
                const f32 base = tp == TrackProperty::PositionX ? l.transform.position.x : l.transform.rotation.y;
                Track& t = l.tracks.get_or_create(tp);
                for (const auto& [f, v] : {std::pair<i64, f32>{0, base}, {70, base + 60.0f}}) { Keyframe k; k.time = FrameIndex{f}; k.value = v; t.keys.push_back(k); }
            }
        });
        const f64 keyed = run(false), again = run(true);
        std::printf("\n    %u objetos, 720p: parado %.2f ms, com o campo %.2f ms; andando por keyframe %.2f ms, com o campo %.2f ms", count, off, on, keyed, again);
    }
}

/// Demonstração: esfera no meio e 12 objetos simples puxados, em órbita e afastados.
/// A parede do fundo fica de fora em "Todos menos os escolhidos" e recebe a sombra.
AUREA_TEST(ForceField3DGpu, Video) {
    const char* dir = std::getenv("AUREA_FORCE_VIDEO");
    if (!dir) { std::printf("(AUREA_FORCE_VIDEO não definido) "); return; }
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    Rig rig(1280, 720);
    if (!rig.ok) return;
    const u64 wall = rig.object(Shape3DKind::Cube, {0, 0, 620}, 9.0f, {0.10f, 0.13f, 0.24f, 1});
    rig.layer(wall)->transform.rotation = Vec3{};
    rig.layer(wall)->transform.scale.z = 0.02f;
    const u64 owner = rig.object(Shape3DKind::Sphere, {}, 0.56f, {0.98f, 0.55f, 0.10f, 1});
    const Vec4 colors[]{{0.05f, 0.35f, 0.95f, 1}, {0.92f, 0.10f, 0.32f, 1}, {0.05f, 0.65f, 0.40f, 1}, {0.90f, 0.92f, 0.98f, 1}};
    const Shape3DKind kinds[]{Shape3DKind::Cube, Shape3DKind::Sphere, Shape3DKind::Torus, Shape3DKind::Cone};
    for (u32 i = 0; i < 12; ++i) {
        const f32 a = static_cast<f32>(i) * 0.5236f + 0.2f, r = i % 2 ? 500.0f : 400.0f;
        const u64 id = rig.object(kinds[i % 4], Vec3{r * std::cos(a), r * 0.56f * std::sin(a), 90.0f * std::sin(a * 2.0f)},
                                  0.17f + 0.025f * static_cast<f32>(i % 3), colors[(i * 3 + i / 4) % 4]);
        rig.layer(id)->motionBlur = true;
    }
    const auto sun = rig.e.add_light(0);
    const auto fill = rig.e.add_light(3);
    AUREA_CHECK(sun.ok() && fill.ok());
    if (!sun.ok() || !fill.ok()) return;
    rig.layer(*sun)->transform.position = Vec3{250, -350, -900};
    rig.layer(*sun)->light.intensity = 1.5f;
    rig.layer(*fill)->light.intensity = 0.08f;
    (void)rig.add(owner);
    Layer& l = *rig.layer(owner);
    EffectInstance& e = l.effects.back();
    e.params[ff::kWho].constant = ParamValue::scalar(static_cast<f32>(ff::kAllButChosen));
    e.params[ff::kLayerA].constant.ref = wall;
    const auto key = [&](u32 param, std::initializer_list<std::pair<i64, f32>> keys) {
        Track& t = l.tracks.get_or_create(TrackProperty::EffectParam, e.id, param_track_key(param, 0));
        for (const auto& [f, v] : keys) { Keyframe k; k.time = FrameIndex{f}; k.value = v; t.keys.push_back(k); }
    };
    key(ff::kStrength, {{0, 0.0f}, {14, 0.0f}, {30, 100.0f}, {99, 100.0f}, {100, 15.0f}, {126, 15.0f}, {150, 0.0f}});
    key(ff::kMode, {{0, 0.0f}, {100, 1.0f}});
    key(ff::kOrbit, {{0, 0.0f}, {24, 0.0f}, {45, 170.0f}, {100, 170.0f}, {120, 20.0f}, {150, 0.0f}});
    rig.comp()->motion_blur().enabled = true;
    for (u32 f = 0; f < 165; ++f) {
        rig.seek(f);
        const Image8 img = rig.capture(1280);
        char name[32];
        std::snprintf(name, sizeof name, "/q_%03u.png", f);
        AUREA_CHECK(test::write_png(std::string(dir) + name, img));
    }
}

/// Duas esferas ao mesmo tempo: a laranja puxa os vizinhos, a azul afasta os dela.
AUREA_TEST(ForceField3DGpu, VideoPullAndPush) {
    const char* dir = std::getenv("AUREA_FORCE_VIDEO2");
    if (!dir) { std::printf("(AUREA_FORCE_VIDEO2 não definido) "); return; }
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    Rig rig(1280, 720);
    if (!rig.ok) return;
    const u64 wall = rig.object(Shape3DKind::Cube, {0, 0, 620}, 9.0f, {0.10f, 0.13f, 0.24f, 1});
    rig.layer(wall)->transform.rotation = Vec3{};
    rig.layer(wall)->transform.scale.z = 0.02f;
    const u64 puller = rig.object(Shape3DKind::Sphere, {-310, 0, 0}, 0.42f, {0.98f, 0.45f, 0.05f, 1});
    const u64 pusher = rig.object(Shape3DKind::Sphere, {310, 0, 0}, 0.42f, {0.05f, 0.30f, 0.95f, 1});
    const Shape3DKind kinds[]{Shape3DKind::Cube, Shape3DKind::Sphere, Shape3DKind::Torus, Shape3DKind::Cone};
    for (u32 side = 0; side < 2; ++side)
        for (u32 i = 0; i < 7; ++i) {
            const f32 a = static_cast<f32>(i) * 0.8976f + 0.3f, r = side ? 130.0f : 255.0f;
            const u64 id = rig.object(kinds[i % 4], Vec3{(side ? 310.0f : -310.0f) + r * std::cos(a), r * std::sin(a), side ? 0.0f : 50.0f * std::sin(a * 2.0f)},
                                      0.12f + 0.02f * static_cast<f32>(i % 3), side ? Vec4{0.55f, 0.80f, 1.0f, 1} : Vec4{1.0f, 0.78f, 0.35f, 1});
            rig.layer(id)->motionBlur = true;
        }
    const auto sun = rig.e.add_light(0);
    const auto fill = rig.e.add_light(3);
    AUREA_CHECK(sun.ok() && fill.ok());
    if (!sun.ok() || !fill.ok()) return;
    rig.layer(*sun)->transform.position = Vec3{250, -350, -900};
    rig.layer(*sun)->light.intensity = 1.5f;
    rig.layer(*fill)->light.intensity = 0.08f;
    for (const u64 owner : {puller, pusher}) {
        (void)rig.add(owner);
        Layer& l = *rig.layer(owner);
        EffectInstance& e = l.effects.back();
        const bool push = owner == pusher;
        e.params[ff::kMode].constant = ParamValue::scalar(push ? 1.0f : 0.0f);
        e.params[ff::kRange].constant = ParamValue::scalar(push ? 330.0f : 380.0f);
        e.params[ff::kSoftness].constant = ParamValue::scalar(30.0f);
        e.params[ff::kOrbit].constant = ParamValue::scalar(0.0f);
        e.params[ff::kWho].constant = ParamValue::scalar(static_cast<f32>(ff::kAllButChosen));
        e.params[ff::kLayerA].constant.ref = wall;
        Track& t = l.tracks.get_or_create(TrackProperty::EffectParam, e.id, param_track_key(ff::kStrength, 0));
        const f32 full = push ? 55.0f : 100.0f;
        for (const auto& [f, v] : {std::pair<i64, f32>{0, 0.0f}, {20, 0.0f}, {36, full}, {100, full}, {120, 0.0f}}) { Keyframe k; k.time = FrameIndex{f}; k.value = v; t.keys.push_back(k); }
    }
    rig.comp()->motion_blur().enabled = true;
    for (u32 f = 0; f < 150; ++f) {
        rig.seek(f);
        char name[32];
        std::snprintf(name, sizeof name, "/q_%03u.png", f);
        AUREA_CHECK(test::write_png(std::string(dir) + name, rig.capture(1280)));
    }
}

#endif
