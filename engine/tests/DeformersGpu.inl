// 1.2.0 (F9) — Deformadores (aurea.rig.deformers) na GPU: o warp move o
// conteúdo da camada, o filho segue o pai, o parâmetro com keyframe dirige a
// forma e o pêndulo dá o mesmo quadro na prévia (scrub) e na exportação
// (sequência, qualidade final). Incluído no fim de test_gpu.cpp.
#include "aurea/effects/Deformers.hpp"
namespace {
f32 deformer_difference(const FloatImage& a, const FloatImage& b) {
    f32 r = 0;
    for (usize i = 0; i < std::min(a.px.size(), b.px.size()); ++i) r = std::max(r, std::fabs(a.px[i] - b.px[i]));
    return r;
}
f32 deformer_region_difference(const FloatImage& a, const FloatImage& b, u32 x0, u32 y0, u32 x1, u32 y1) {
    f32 r = 0;
    for (u32 y = y0; y < y1; ++y)
        for (u32 x = x0; x < x1; ++x)
            for (u32 c = 0; c < 4; ++c) r = std::max(r, std::fabs(a.at(x, y)[c] - b.at(x, y)[c]));
    return r;
}
DeformerNode deformer_full(u32 div) {
    DeformerNode d;
    d.name = "Body";
    d.cols = d.rows = div;
    return d;
}
} // namespace

AUREA_TEST(DeformersGpu, WarpMovesTheLayerAndChildRidesOnParent) {
    AUREA_REQUIRE_GPU();
    Scene scene(192, 144);
    auto gradient = uniform_image(96, 64, 0, 0, 80);
    for (u32 y = 0; y < 64; ++y)
        for (u32 x = 0; x < 96; ++x) {
            gradient.rgba[(usize(y) * 96 + x) * 4] = static_cast<u8>(x * 255 / 95);
            gradient.rgba[(usize(y) * 96 + x) * 4 + 1] = static_cast<u8>(y * 255 / 63);
        }
    const auto id = scene.image(std::move(gradient), 96, 72);   // camada em (48..144, 40..104)
    const auto original = scene.render();
    scene.add_effect(id, deformer::kDeformersKey);
    // Rig vazio e grade parada: a camada sai igual.
    AUREA_CHECK_NEAR(deformer_difference(original, scene.render()), 0, 1.0f / 255.0f);
    auto fx = [&]() -> EffectInstance& { return scene.comp->layer(id)->effects.back(); };
    fx().deformerRig.deformers.push_back(deformer_full(4));
    AUREA_CHECK_NEAR(deformer_difference(original, scene.render()), 0, 1.0f / 255.0f);
    // O ponto do meio (2, 2) vai meia célula (1/8 da camada, 12 px) para a direita.
    auto& body = fx().deformerRig.deformers[0];
    body.base.assign(deformer::point_count(body), Vec2{});
    body.base[2 * 5 + 2] = Vec2{0.125f, 0.0f};
    const auto moved = scene.render();
    AUREA_CHECK(deformer_region_difference(original, moved, 80, 60, 120, 84) > 0.05f);
    AUREA_CHECK(deformer_region_difference(original, moved, 50, 42, 58, 48) < 0.02f);
    AUREA_CHECK(deformer_region_difference(original, moved, 136, 96, 142, 102) < 0.02f);
    // A cor do centro (x = 96) aparece 12 px à direita (x = 108).
    for (u32 c = 0; c < 2; ++c) AUREA_CHECK_NEAR(moved.at(108, 72)[c], original.at(96, 72)[c], 0.03f);
    // Um filho parado não muda nada; o filho dobrado anda POR CIMA do pai.
    DeformerNode head;
    head.name = "Head";
    head.parent = 0;
    head.cols = head.rows = 4;
    head.x0 = 0.25f; head.y0 = 0.25f; head.x1 = 0.75f; head.y1 = 0.75f;
    fx().deformerRig.deformers.push_back(head);
    AUREA_CHECK_NEAR(deformer_difference(moved, scene.render()), 0, 1.0f / 255.0f);
    auto& h = fx().deformerRig.deformers[1];
    h.base.assign(deformer::point_count(h), Vec2{});
    h.base[2 * 5 + 2] = Vec2{0.0f, 0.0625f};   // o centro do filho desce meia célula (4 px)
    const auto both = scene.render();
    // A cor do centro: 12 px à direita pelo pai e 4 px para baixo pelo filho.
    for (u32 c = 0; c < 2; ++c) AUREA_CHECK_NEAR(both.at(108, 76)[c], original.at(96, 72)[c], 0.04f);
}

AUREA_TEST(DeformersGpu, KeyedParameterDrivesShapeAndPreviewEqualsExport) {
    AUREA_REQUIRE_GPU();
    Scene scene(192, 144);
    auto stripes = uniform_image(96, 64, 0, 0, 80);
    for (u32 y = 0; y < 64; ++y)
        for (u32 x = 0; x < 96; ++x) {
            stripes.rgba[(usize(y) * 96 + x) * 4] = (x / 6) % 2 ? 230 : 20;
            stripes.rgba[(usize(y) * 96 + x) * 4 + 1] = static_cast<u8>(y * 4);
        }
    const auto id = scene.image(std::move(stripes), 96, 72);
    const auto original = scene.render();
    EffectInstance& e = scene.add_effect(id, deformer::kDeformersKey);
    // Angle X (keyframe 0 → 30 entre os quadros 0 e 10) dirige a cabeça; o
    // pêndulo leva Angle X ao Hair Sway, que dirige o cabelo.
    DeformerRig& rig = e.deformerRig;
    rig.params = {DeformerParam{"Angle X", -30.0f, 30.0f, 0.0f}, DeformerParam{"Hair Sway", -1.0f, 1.0f, 0.0f}};
    DeformerNode headNode = deformer_full(4);
    headNode.name = "Head";
    headNode.paramA = 0;
    const usize n = deformer::point_count(headNode);
    DeformerKeyform k0, k30;
    k0.a = 0.0f; k0.offsets.assign(n, Vec2{});
    k30.a = 30.0f; k30.offsets.assign(n, Vec2{});
    k30.offsets[2 * 5 + 2] = Vec2{0.2f, 0.0f};
    headNode.keyforms = {k0, k30};
    DeformerNode hair = deformer_full(4);
    hair.name = "Hair";
    hair.parent = 0;
    hair.y0 = 0.5f;
    hair.paramA = 1;
    DeformerKeyform hl, hr;
    hl.a = -1.0f; hl.offsets.assign(n, Vec2{});
    hr.a = 1.0f; hr.offsets.assign(n, Vec2{});
    for (u32 c = 0; c <= 4; ++c) { hl.offsets[4 * 5 + c] = Vec2{-0.1f, 0.0f}; hr.offsets[4 * 5 + c] = Vec2{0.1f, 0.0f}; }
    hair.keyforms = {hl, hr};
    rig.deformers = {headNode, hair};
    rig.pendulums = {DeformerPendulum{0, 1, 0.5f, 0.6f, 0.3f, true}};
    Layer* l = scene.comp->layer(id);
    Track& t = l->tracks.get_or_create(TrackProperty::EffectParam, e.id, param_track_key(deformer::value_param(0), 0));
    (void)t.set(FrameIndex{0}, 0.0f);
    (void)t.set(FrameIndex{10}, 30.0f);
    // Quadro 0: parado (Hair Sway = 0 também, a física começa assentada).
    deformer::pendulum_cache_clear();
    AUREA_CHECK_NEAR(deformer_difference(original, scene.render(FrameIndex{0})), 0, 1.0f / 255.0f);
    // Prévia: pula direto para o 14 (cache vazio). Exportação: 0..14 em
    // sequência, qualidade final. O mesmo quadro.
    deformer::pendulum_cache_clear();
    const auto preview = scene.render(FrameIndex{14});
    deformer::pendulum_cache_clear();
    FloatImage exported;
    for (i64 f = 0; f <= 14; ++f) exported = scene.render(FrameIndex{f}, 1, true);
    AUREA_CHECK_NEAR(deformer_difference(preview, exported), 0, 1.0f / 255.0f);
    // E a cabeça virou (o miolo andou), com o cabelo se mexendo pela física.
    AUREA_CHECK(deformer_region_difference(original, preview, 80, 60, 120, 84) > 0.05f);
    f32 vals[deformer::kMaxParams];
    deformer::values_at(*l, scene.comp->layer(id)->effects.back(), 14.0, scene.comp->fps(), vals);
    AUREA_CHECK(std::fabs(vals[1]) > 0.02f);
}
