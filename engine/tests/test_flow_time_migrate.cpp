// =============================================================================
//  1.2.0 — projeto antigo com Flow Retime / Flow Motion Blur abre com o Retime
//  óptico / Motion Blur por vetores (effects/builtin/FlowTimeMigrate.cpp).
//  Sem GPU: só o modelo e o arquivo.
// =============================================================================
#include "TestFramework.hpp"
#include "aurea/animation/Curve.hpp"
#include "aurea/effects/EffectRegistry.hpp"
#include "aurea/effects/FlowTimeMigrate.hpp"
#include "aurea/hyper/Hyper.hpp"
#include "aurea/project/Project.hpp"
#include "aurea/project/Serialization.hpp"

#include <cstring>
#include <vector>

using namespace aurea;

namespace {

EffectInstance old_effect(const char* key, u32 id, std::initializer_list<f32> values) {
    EffectInstance e;
    e.id = id;
    e.type = effect_type_id(key);
    for (f32 v : values) {
        ParamSlot s;
        s.constant = ParamValue::scalar(v);
        e.params.push_back(s);
    }
    return e;
}

f32 value(const EffectInstance& e, u32 i) { return i < e.params.size() ? e.params[i].constant.v[0] : -12345.0f; }

const EffectRegistry& registry() {
    static EffectRegistry r;
    static const bool ready = (register_builtin_effects(r), true);
    (void)ready;
    return r;
}

} // namespace

// Os padrões que a conversão escreve são os do registro (mesma ordem, mesmo
// número de parâmetros), e os efeitos antigos não estão mais no catálogo.
AUREA_TEST(FlowTimeMigrate, DefaultsMatchRegistryAndOldKeysAreGone) {
    const EffectRegistry& r = registry();
    AUREA_CHECK(r.params(effect_type_id(effect_keys::kFlowRetimeLegacy)) == nullptr);
    AUREA_CHECK(r.params(effect_type_id(effect_keys::kFlowMotionBlurLegacy)) == nullptr);
    const ParameterRegistry* retime = r.params(effect_type_id(effect_keys::kOpticalRetime));
    const ParameterRegistry* blur = r.params(effect_type_id(effect_keys::kVectorMotionBlur));
    AUREA_CHECK(retime && blur);
    if (!retime || !blur) return;
    // Os controles dos plugins, na ordem (o índice fica fixo no projeto).
    static const char* const kRetimeIds[] = {"display", "time_remap_mode", "speed", "frame", "tracking", "frame_interp", "warping",
                                             "smart_blend", "motion_sensitivity", "image_prep", "track_rgba", "motion_blur_comp",
                                             "mark_segments", "input_fps", "replace_duplicates", "duplicate_sensitivity"};
    static const char* const kBlurIds[] = {"display", "track_frame", "image_prep", "track_rgba", "blur_amount", "sensitivity", "quality"};
    AUREA_CHECK_EQ(retime->count(), 16u);
    AUREA_CHECK_EQ(blur->count(), 7u);
    for (u32 i = 0; i < 16 && i < retime->count(); ++i) AUREA_CHECK_MSG(std::strcmp(retime->at(i).id, kRetimeIds[i]) == 0, kRetimeIds[i]);
    for (u32 i = 0; i < 7 && i < blur->count(); ++i) AUREA_CHECK_MSG(std::strcmp(blur->at(i).id, kBlurIds[i]) == 0, kBlurIds[i]);
    // Padrões dos plugins: 50 %, Melhor, Mistura, Inverso, sensibilidade 70,
    // compensação 0; desfoque 0,5 (180°), sensibilidade 70, quadro anterior.
    AUREA_CHECK_EQ(retime->at(2).defaultValue.v[0], 50.0f);
    AUREA_CHECK_EQ(retime->at(4).defaultValue.v[0], 4.0f);
    AUREA_CHECK_EQ(retime->at(5).defaultValue.v[0], 1.0f);
    AUREA_CHECK_EQ(retime->at(8).defaultValue.v[0], 70.0f);
    AUREA_CHECK_EQ(retime->at(11).defaultValue.v[0], 0.0f);
    AUREA_CHECK_EQ(blur->at(1).defaultValue.v[0], 0.0f);
    AUREA_CHECK_EQ(blur->at(4).defaultValue.v[0], 0.5f);
    AUREA_CHECK_EQ(blur->at(5).defaultValue.v[0], 70.0f);
    AUREA_CHECK_EQ(retime->find("tracking"), hyper::kFlowRetimeVectorsParam);
    // A conversão de um efeito "vazio" (tudo no padrão antigo) devolve os padrões novos
    // menos o que precisa mudar para ficar igual ao de antes.
    Layer l;
    l.effects.push_back(old_effect(effect_keys::kFlowRetimeLegacy, 1, {50, 2, 1, 0, 0, 10, 50}));
    l.effects.push_back(old_effect(effect_keys::kFlowMotionBlurLegacy, 2, {100, 180, 1}));
    AUREA_CHECK(migrate_flow_time_effects(l));
    AUREA_CHECK_EQ(l.effects[0].params.size(), static_cast<usize>(retime->count()));
    AUREA_CHECK_EQ(l.effects[1].params.size(), static_cast<usize>(blur->count()));
    for (u32 i = 0; i < retime->count(); ++i)
        if (i != 4) AUREA_CHECK_EQ(value(l.effects[0], i), retime->at(i).defaultValue.v[0]);
    AUREA_CHECK_EQ(value(l.effects[0], 4), 3.0f);   // Boa → Alto (o mesmo fluxo)
    for (u32 i = 0; i < blur->count(); ++i)
        if (i != 1) AUREA_CHECK_EQ(value(l.effects[1], i), blur->at(i).defaultValue.v[0]);
    AUREA_CHECK_EQ(value(l.effects[1], 1), 1.0f);   // o antigo media com o quadro seguinte
    AUREA_CHECK(!migrate_flow_time_effects(l));      // de novo: nada a fazer
}

// Cada opção antiga vai para a equivalente, e as trilhas (keyframes) vão junto.
AUREA_TEST(FlowTimeMigrate, OldParametersAndKeyframesMapToEquivalents) {
    Layer l;
    l.effects.push_back(old_effect(effect_keys::kFlowRetimeLegacy, 7, {30, 2, 3, 100, 1, 25, 80}));
    l.effects.push_back(old_effect(effect_keys::kFlowRetimeLegacy, 8, {50, 0, 2, 0, 0, 10, 50}));
    l.effects.push_back(old_effect(effect_keys::kFlowRetimeLegacy, 9, {50, 1, 0, 0, 0, 10, 50}));
    l.effects.push_back(old_effect(effect_keys::kFlowMotionBlurLegacy, 10, {200, 90, 2}));
    l.effects.back().enabled = false;
    // Velocidade animada do primeiro e quantidade animada do desfoque.
    Track& speed = l.tracks.get_or_create(TrackProperty::EffectParam, 7, param_track_key(0, 0));
    speed.set(FrameIndex{0}, 100.0f, Interpolation::Linear);
    speed.set(FrameIndex{30}, 20.0f, Interpolation::Hold);
    Track& blurComp = l.tracks.get_or_create(TrackProperty::EffectParam, 7, param_track_key(3, 0));
    blurComp.set(FrameIndex{10}, 200.0f, Interpolation::Linear);
    Track& amount = l.tracks.get_or_create(TrackProperty::EffectParam, 10, param_track_key(0, 0));
    amount.set(FrameIndex{0}, 0.0f, Interpolation::Linear);
    amount.set(FrameIndex{20}, 400.0f, Interpolation::Linear);
    AUREA_CHECK(migrate_flow_time_effects(l));
    const EffectInstance& a = l.effects[0];
    AUREA_CHECK_EQ(a.type, effect_type_id(effect_keys::kOpticalRetime));
    AUREA_CHECK_EQ(a.id, 7u);
    AUREA_CHECK_EQ(value(a, 2), 30.0f);
    AUREA_CHECK_EQ(value(a, 4), 5.0f);    // Neural continua Neural
    AUREA_CHECK_EQ(value(a, 5), 1.0f);
    AUREA_CHECK_EQ(value(a, 6), 1.0f);    // Fantasma ↔ Deformação 80 % → Direto
    AUREA_CHECK_NEAR(value(a, 11), 0.5f, 1e-6);   // 100 % → 0,5
    AUREA_CHECK_EQ(value(a, 14), 1.0f);
    AUREA_CHECK_EQ(value(a, 15), 25.0f);
    const Track* s = l.tracks.find(TrackProperty::EffectParam, 7, param_track_key(2, 0));
    AUREA_CHECK(s && s->keys.size() == 2 && s->keys[1].value == 20.0f && s->keys[1].interp == Interpolation::Hold);
    AUREA_CHECK(l.tracks.find(TrackProperty::EffectParam, 7, param_track_key(0, 0)) == nullptr);
    const Track* c = l.tracks.find(TrackProperty::EffectParam, 7, param_track_key(11, 0));
    AUREA_CHECK(c && c->keys.size() == 1 && std::abs(c->keys[0].value - 1.0f) < 1e-6f);
    // Mais próximo e Mistura (sem vetores).
    AUREA_CHECK_EQ(value(l.effects[1], 4), 0.0f);
    AUREA_CHECK_EQ(value(l.effects[1], 5), 0.0f);
    AUREA_CHECK_EQ(value(l.effects[2], 4), 0.0f);
    AUREA_CHECK_EQ(value(l.effects[2], 5), 1.0f);
    // 200 % × 90° = 0,5; quantidade animada: 400 % → 400 × 90 / 36000 = 1.
    const EffectInstance& b = l.effects[3];
    AUREA_CHECK_EQ(b.type, effect_type_id(effect_keys::kVectorMotionBlur));
    AUREA_CHECK(!b.enabled);
    AUREA_CHECK_NEAR(value(b, 4), 0.5f, 1e-6);
    AUREA_CHECK_EQ(value(b, 6), 2.0f);
    const Track* t = l.tracks.find(TrackProperty::EffectParam, 10, param_track_key(4, 0));
    AUREA_CHECK(t && t->keys.size() == 2 && std::abs(t->keys[1].value - 1.0f) < 1e-6f);
}

// O arquivo: um projeto gravado com os efeitos antigos abre já convertido.
AUREA_TEST(FlowTimeMigrate, SavedProjectReopensConverted) {
    auto created = Project::create_new(1280, 720, 30.0, "antigo");
    AUREA_CHECK(created.ok());
    if (!created.ok()) return;
    Project original = std::move(*created);
    Composition* root = original.timeline().composition(original.timeline().root());
    const LayerId id = root->add_layer(LayerKind::Video, "clipe");
    Layer* layer = root->layer(id);
    layer->effects.push_back(old_effect(effect_keys::kFlowRetimeLegacy, 3, {40, 2, 2, 0, 0, 10, 50}));
    layer->effects.push_back(old_effect(effect_keys::kFlowMotionBlurLegacy, 4, {100, 180, 0}));
    std::vector<u8> bytes;
    AUREA_CHECK(ProjectSerializer::encode(original, SaveOptions{}, bytes).ok());
    Project restored;
    AUREA_CHECK(ProjectSerializer::load_bytes(restored, bytes.data(), bytes.size(), LoadOptions{}).ok());
    const Composition* c = restored.timeline().composition(restored.timeline().root());
    u32 found = 0;
    if (c) c->layers().for_each([&](LayerId, const Layer& l) {
        if (l.effects.size() != 2) return;
        ++found;
        AUREA_CHECK_EQ(l.effects[0].type, effect_type_id(effect_keys::kOpticalRetime));
        AUREA_CHECK_EQ(value(l.effects[0], 2), 40.0f);
        AUREA_CHECK_EQ(value(l.effects[0], 4), 4.0f);   // Melhor
        AUREA_CHECK_EQ(l.effects[1].type, effect_type_id(effect_keys::kVectorMotionBlur));
        AUREA_CHECK_NEAR(value(l.effects[1], 4), 0.5f, 1e-6);
        AUREA_CHECK_EQ(value(l.effects[1], 6), 0.0f);   // Rápida → Rascunho
    });
    AUREA_CHECK_EQ(found, 1u);
}
