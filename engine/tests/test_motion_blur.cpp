#include "TestFramework.hpp"
#include "MockBackend.hpp"
#include "aurea/effects/EffectGraph.hpp"
#include "aurea/project/Project.hpp"
#include "aurea/project/Serialization.hpp"
#include "aurea/render/Renderer.hpp"
#include "aurea/scene3d/RepeatLayout.hpp"
#include "aurea/text/FontManager.hpp"
#include "aurea/text/TextAnimator.hpp"
#include <cmath>
#include <limits>

using namespace aurea;

namespace {
struct MorphExposureFixture {
    test::MockBackend backend;
    EffectRegistry effects;
    Renderer renderer;
    Project project;
    Composition* comp = nullptr;
    std::shared_ptr<const scene3d::SceneAsset> model;

    explicit MorphExposureFixture(u32 vertexCount) {
        register_builtin_effects(effects);
        (void)renderer.initialize(backend, effects);
        project = std::move(*Project::create_new(320, 180, 30, "morph exposure"));
        comp = project.timeline().composition(project.timeline().root());
        auto source = std::make_shared<scene3d::SceneAsset>();
        scene3d::Primitive primitive;
        primitive.positions.resize(vertexCount);
        for (u32 i = 0; i < vertexCount; ++i)
            primitive.positions[i] = Vec3{static_cast<f32>(i % 2), static_cast<f32>((i / 2) % 2), 0};
        primitive.indices = {0, 1, 2};
        primitive.bounds.min = Vec3{0, 0, 0}; primitive.bounds.max = Vec3{1, 1, 0};
        primitive.morphTargets.resize(1);
        primitive.morphTargets[0].positions.assign(vertexCount, Vec3{1, 0, 0});
        scene3d::Mesh mesh; mesh.bounds = primitive.bounds;
        mesh.primitives.push_back(std::move(primitive)); mesh.morphWeights = {0};
        source->meshes.push_back(std::move(mesh));
        scene3d::Node node; node.mesh = 0; source->nodes.push_back(std::move(node));
        source->roots = {0}; source->bounds = source->meshes[0].bounds;
        scene3d::Animation animation; animation.duration = 1;
        scene3d::AnimSampler sampler; sampler.times = {0, 1}; sampler.values = {0, 1}; sampler.components = 1;
        animation.samplers.push_back(std::move(sampler));
        animation.channels.push_back({0, scene3d::AnimPath::Weights, 0});
        source->animations.push_back(std::move(animation));
        model = std::move(source);
        renderer.set_model_lookup([](void* context, AssetId) {
            return *static_cast<std::shared_ptr<const scene3d::SceneAsset>*>(context);
        }, &model);
        Asset asset; asset.kind = AssetKind::Model3D;
        const auto aid = project.add_asset(std::move(asset));
        const auto id = comp->add_layer(LayerKind::Model3D, "deforming mesh");
        auto* layer = comp->layer(id);
        layer->model.scene = aid; layer->model.animationClip = 0; layer->model.unitScale = 60;
        layer->transform.position = Vec3{160, 90, 0}; layer->threeD = true; layer->motionBlur = true;
        comp->motion_blur().enabled = true;
        comp->motion_blur().samples = 16; comp->motion_blur().adaptiveLimit = 64;
    }

    void prepare(FrameSnapshot& snapshot, bool finalQuality, bool bounded = true,
                 u64 budget = 32ull << 20) {
        RenderSettings settings; settings.finalQuality = finalQuality;
        settings.boundedSceneExposure = bounded; settings.sceneExposureBatchBudgetBytes = budget;
        renderer.prepare(*comp, project, FrameIndex{15}, nullptr, nullptr, nullptr,
            settings, 1, 0, DecodeMode::Still, 1.f, snapshot);
    }

    CompositionId wrap_in_parent(u32 copies) {
        const auto child = project.timeline().root();
        const auto parent = project.timeline().create_composition("exposure parent", 320, 180, 30);
        project.timeline().set_root(parent);
        (void)project.timeline().set_current(parent);
        comp = project.timeline().composition(parent);
        for (u32 i = 0; i < copies; ++i) {
            const auto id = comp->add_layer(LayerKind::Composition, "shared model child");
            comp->layer(id)->nested.composition = child;
        }
        return child;
    }

    LayerId add_text(u32 glyphs, bool animated) {
        const auto id = comp->add_layer(LayerKind::Text, "exposure text");
        auto* layer = comp->layer(id);
        layer->text.content.assign(glyphs, 'W');
        layer->text.size = 5;
        layer->motionBlur = animated;
        if (animated) {
            TextAnimator animator;
            animator.props = kTextPropPosition;
            layer->text.animators.push_back(std::move(animator));
            auto& x = layer->tracks.get_or_create(TrackProperty::TextAnimParam, 0, text::kPosX);
            x.set(FrameIndex{0}, -30); x.set(FrameIndex{30}, 30);
        }
        return id;
    }

    void add_effect(LayerId id, const char* key) {
        Layer* l = comp->layer(id);
        EffectInstance e;
        e.id = l->alloc_effect_id();
        e.type = effect_type_id(key);
        initialize_instance(e, *effects.params(e.type));
        l->effects.push_back(std::move(e));
    }
};
}

AUREA_TEST(MotionBlur, AnimatedTextWithEffectsStaysBoundedInPreviewOnly) {
    MorphExposureFixture f(4);
    f.comp->layer(f.comp->order().at(0))->visible = false;
    const auto id = f.add_text(8, true);
    AUREA_CHECK(text::FontManager::instance().font_for(f.comp->layer(id)->text) != nullptr);
    FrameSnapshot plain; f.prepare(plain, false);
    AUREA_CHECK_EQ(plain.layers.size(), 1u); if (plain.layers.empty()) return;
    AUREA_CHECK(plain.layers[0].source.glyphSets > 6u);

    f.add_effect(id, effect_keys::kGaussianBlur);
    FrameSnapshot preview; f.prepare(preview, false);
    AUREA_CHECK_EQ(preview.layers.size(), 1u); if (preview.layers.empty()) return;
    AUREA_CHECK(preview.layers[0].source.glyphSets >= 2u && preview.layers[0].source.glyphSets <= 6u);
    // Still layer: the glyphs integrate in the source, the chain runs once.
    AUREA_CHECK(preview.layers[0].blurMatrices.empty());

    FrameSnapshot exported; f.prepare(exported, true);
    AUREA_CHECK_EQ(exported.layers.size(), 1u); if (exported.layers.empty()) return;
    AUREA_CHECK(exported.layers[0].source.glyphSets > 6u);
    AUREA_CHECK(exported.layers[0].blurMatrices.empty());

    // A moving layer keeps one matrix per instant, so its trail stays correct.
    auto& x = f.comp->layer(id)->tracks.get_or_create(TrackProperty::PositionX);
    x.set(FrameIndex{0}, 40); x.set(FrameIndex{30}, 280);
    FrameSnapshot moving; f.prepare(moving, false);
    AUREA_CHECK_EQ(moving.layers.size(), 1u); if (moving.layers.empty()) return;
    AUREA_CHECK_EQ(moving.layers[0].blurMatrices.size(), static_cast<usize>(moving.layers[0].source.glyphSets));
    AUREA_CHECK(moving.layers[0].source.glyphSets <= 6u);
}

AUREA_TEST(MotionBlur, TextAnimatorThatChangesNothingInTheShutterCostsOneSample) {
    MorphExposureFixture f(4);
    f.comp->layer(f.comp->order().at(0))->visible = false;
    const auto id = f.add_text(8, true);
    auto& x = f.comp->layer(id)->tracks.get_or_create(TrackProperty::TextAnimParam, 0, text::kPosX);
    x.keys.clear(); x.set(FrameIndex{0}, 12); x.set(FrameIndex{100}, 12);
    FrameSnapshot held; f.prepare(held, true);
    AUREA_CHECK_EQ(held.layers.size(), 1u); if (held.layers.empty()) return;
    AUREA_CHECK_EQ(held.layers[0].source.glyphSets, 1u);

    // Opacity moves no corner: it must still be sampled.
    TextAnimator fade; fade.props = kTextPropOpacity;
    f.comp->layer(id)->text.animators.push_back(std::move(fade));
    auto& opacity = f.comp->layer(id)->tracks.get_or_create(TrackProperty::TextAnimParam, 1, text::kOpacity);
    opacity.set(FrameIndex{0}, 0); opacity.set(FrameIndex{30}, 100);
    FrameSnapshot fading; f.prepare(fading, true);
    AUREA_CHECK_EQ(fading.layers.size(), 1u); if (fading.layers.empty()) return;
    AUREA_CHECK(fading.layers[0].source.glyphSets >= 16u);
}

AUREA_TEST(MotionBlur, GroupsKeepTheBlurOfTheLayersMovedIntoThem) {
    Project project = std::move(*Project::create_new(320, 180, 30, "old group"));
    auto& tl = project.timeline();
    auto* root = tl.composition(tl.root());
    root->motion_blur().enabled = true; root->motion_blur().shutterAngle = 270;
    const auto middleId = tl.create_composition("middle", 320, 180, 30);
    const auto leafId = tl.create_composition("leaf", 320, 180, 30);
    root = tl.composition(tl.root());
    root->layer(root->add_layer(LayerKind::Composition, "middle"))->nested.composition = middleId;
    auto* middle = tl.composition(middleId);
    middle->layer(middle->add_layer(LayerKind::Shape, "flag"))->motionBlur = true;
    middle->layer(middle->add_layer(LayerKind::Composition, "leaf"))->nested.composition = leafId;
    auto* leaf = tl.composition(leafId);
    leaf->layer(leaf->add_layer(LayerKind::Shape, "deep"))->motionBlur = true;
    const auto plainId = tl.create_composition("no flags", 320, 180, 30);
    root = tl.composition(tl.root());
    root->layer(root->add_layer(LayerKind::Composition, "no flags"))->nested.composition = plainId;
    inherit_group_motion_blur(project);
    AUREA_CHECK(tl.composition(middleId)->motion_blur().enabled);
    AUREA_CHECK_NEAR(tl.composition(leafId)->motion_blur().shutterAngle, 270.f, .001f);
    AUREA_CHECK(tl.composition(leafId)->motion_blur().enabled);
    AUREA_CHECK(!tl.composition(plainId)->motion_blur().enabled);
}

#include "BoundedSceneExposureTests.inl"

AUREA_TEST(MotionBlur, ModelReplicasUseTheParametersOfEachShutterSample) {
    MorphExposureFixture f(4);
    const auto id = f.comp->order().at(0);
    Layer* layer = f.comp->layer(id);
    layer->model.animationClip = -1;
    f.add_effect(id, repeat_layout::kModelKey);
    auto& repeat = layer->effects.back();
    constexpr u32 copies = 8;
    repeat.params[repeat_layout::Count].constant = ParamValue::scalar(copies);
    repeat.params[repeat_layout::Spacing].constant = ParamValue::vec3(0, 0, 0);
    auto& spacing = layer->tracks.get_or_create(TrackProperty::EffectParam, repeat.id,
        param_track_key(repeat_layout::Spacing, 0));
    spacing.set(FrameIndex{0}, 20);
    spacing.set(FrameIndex{30}, 80);

    FrameSnapshot snapshot;
    f.prepare(snapshot, true);
    AUREA_CHECK(!f.renderer.take_incomplete());
    AUREA_CHECK_EQ(snapshot.scenes.size(), 1u);
    if (snapshot.scenes.empty()) return;
    const auto& frames = snapshot.scenes.front().blurFrames;
    AUREA_CHECK(frames.size() >= 16);
    if (frames.empty()) return;
    for (const auto& frame : frames) {
        AUREA_CHECK_EQ(frame.instances.size(), copies);
        const f32 step = spacing.value_or_f(15.0 + frame.subFrame, 0);
        for (u32 i = 0; i < frame.instances.size(); ++i) {
            const auto& instance = frame.instances[i];
            AUREA_CHECK_EQ(instance.replicaIndex, i + 1);
            AUREA_CHECK_NEAR(instance.world.col[3].x, 160.f + (i - (copies - 1) * .5f) * step, .001f);
        }
    }
}

AUREA_TEST(MotionBlur, MorphOnlyAnimationEvaluatesEveryExposureTime) {
    MorphExposureFixture f(4);
    FrameSnapshot snapshot; f.prepare(snapshot, true);
    AUREA_CHECK(!f.renderer.take_incomplete());
    AUREA_CHECK_EQ(snapshot.scenes.size(), 1u); if (snapshot.scenes.empty()) return;
    const auto& frames = snapshot.scenes[0].blurFrames;
    AUREA_CHECK(frames.size() >= 16); if (frames.empty()) return;
    f32 previous = -1;
    for (const auto& frame : frames) {
        AUREA_CHECK_EQ(frame.instances.size(), 1u); if (frame.instances.empty()) return;
        const auto& instance = frame.instances[0];
        AUREA_CHECK(!instance.sharedPose);
        AUREA_CHECK_EQ(instance.pose().morphWeights.size(), 1u);
        if (instance.pose().morphWeights.empty()) return;
        AUREA_CHECK_EQ(instance.pose().morphWeights[0].size(), 1u);
        if (instance.pose().morphWeights[0].empty()) return;
        const f32 weight = instance.pose().morphWeights[0][0];
        AUREA_CHECK(weight > previous);
        AUREA_CHECK_NEAR(weight, (15. + frame.subFrame) / 30., .00001);
        AUREA_CHECK_NEAR(instance.world.col[3].x, frames.front().instances[0].world.col[3].x, .00001);
        previous = weight;
    }
}

AUREA_TEST(MotionBlur, DenseMorphUploadsAreAdmittedBeforeSampleExpansion) {
    // The pose has only one node. Counting CPU pose vectors alone used to admit
    // 16+ independent multi-megabyte GPU vertex uploads retained by one fence.
    MorphExposureFixture f(100000);
    FrameSnapshot snapshot; f.prepare(snapshot, true);
    // 0.3.2: o quadro sai completo com as amostras que cabem no orçamento fixo
    // (nunca as 16+ pedidas) e a redução é avisada — antes recusava o quadro.
    AUREA_CHECK(!f.renderer.take_incomplete());
    AUREA_CHECK_EQ(f.renderer.take_reductions(), 0u);
    AUREA_CHECK_EQ(snapshot.scenes.size(), 1u); if (snapshot.scenes.empty()) return;
    AUREA_CHECK(snapshot.scenes[0].blurFrames.size() >= 2);
    AUREA_CHECK_EQ(snapshot.scenes[0].blurFrames.size(), 16u);
    AUREA_CHECK_EQ(snapshot.scenes[0].instances.size(), 1u);
    f.prepare(snapshot, false);
    AUREA_CHECK(!f.renderer.take_incomplete());
    AUREA_CHECK_EQ(snapshot.scenes.size(), 1u); if (snapshot.scenes.empty()) return;
    const auto& frames = snapshot.scenes[0].blurFrames;
    AUREA_CHECK(frames.size() >= 2);
    AUREA_CHECK(frames.size() <= 5);
}

AUREA_TEST(MotionBlur, DenseZeroWeightTargetsDoNotReserveDeformationUploads) {
    for (bool transformClip : {false, true}) {
        MorphExposureFixture f(100000);
        auto asset = std::const_pointer_cast<scene3d::SceneAsset>(f.model);
        auto* layer = f.comp->layer(f.comp->order().at(0));
        layer->model.animationClip = transformClip ? 0 : -1;
        if (transformClip) {
            auto& sampler = asset->animations[0].samplers[0];
            sampler.components = 3; sampler.values = {0,0,0, 1,0,0};
            asset->animations[0].channels[0].path = scene3d::AnimPath::Translation;
        } else {
            auto& position = layer->tracks.get_or_create(TrackProperty::PositionX);
            position.set(FrameIndex{0}, 100); position.set(FrameIndex{30}, 200);
        }
        FrameSnapshot snapshot; f.prepare(snapshot, true);
        AUREA_CHECK(!f.renderer.take_incomplete());
        AUREA_CHECK_EQ(snapshot.scenes.size(), 1u); if (snapshot.scenes.empty()) return;
        AUREA_CHECK_EQ(snapshot.scenes[0].blurFrames.size(), 16u);
        for (const auto& frame : snapshot.scenes[0].blurFrames) {
            AUREA_CHECK_EQ(frame.instances.size(), 1u); if (frame.instances.empty()) return;
            const auto& pose = frame.instances[0].pose();
            const auto& weights = !pose.morphWeights[0].empty() ? pose.morphWeights[0] : asset->meshes[0].morphWeights;
            AUREA_CHECK_EQ(weights.size(), 1u); AUREA_CHECK_NEAR(weights[0], 0.f, .00001f);
        }
    }
}

AUREA_TEST(MotionBlur, StaticNonzeroMorphAndZeroCenterAnimatedMorphKeepTheirUploadAllowance) {
    for (bool animated : {false, true}) {
        MorphExposureFixture f(100000);
        auto asset = std::const_pointer_cast<scene3d::SceneAsset>(f.model);
        auto* layer = f.comp->layer(f.comp->order().at(0));
        if (animated) {
            auto& sampler = asset->animations[0].samplers[0];
            sampler.times = {.499f, .5f, .501f}; sampler.values = {0,0,1};
        } else {
            layer->model.animationClip = -1;
            asset->meshes[0].morphWeights = {.5f};
            auto& position = layer->tracks.get_or_create(TrackProperty::PositionX);
            position.set(FrameIndex{0}, 100); position.set(FrameIndex{30}, 200);
        }
        FrameSnapshot snapshot; f.prepare(snapshot, true);
        AUREA_CHECK(!f.renderer.take_incomplete());
        AUREA_CHECK_EQ(f.renderer.take_reductions(), 0u);
        AUREA_CHECK_EQ(snapshot.scenes.size(), 1u); if (snapshot.scenes.empty()) return;
        AUREA_CHECK_EQ(snapshot.scenes[0].blurFrames.size(), 16u);
        AUREA_CHECK_EQ(snapshot.sceneExposureBatches.size(), 1u);
        if (!snapshot.sceneExposureBatches.empty())
            AUREA_CHECK_EQ(snapshot.sceneExposureBatches[0].sharedGeometryBytes > 0, !animated);
        if (animated) {
            AUREA_CHECK_EQ(snapshot.scenes[0].instances.size(), 1u); if (snapshot.scenes[0].instances.empty()) return;
            const auto& weights = snapshot.scenes[0].instances[0].pose().morphWeights[0];
            AUREA_CHECK_EQ(weights.size(), 1u); AUREA_CHECK_NEAR(weights[0], 0.f, .00001f);
        } else {
            // A non-staged group (for example, inside a composition) keeps
            // one immutable upload, rather than exceeding 32 MiB with copies.
            f.prepare(snapshot, true, false);
            AUREA_CHECK(!f.renderer.take_incomplete());
            AUREA_CHECK(!f.renderer.take_memory_short());
            AUREA_CHECK_EQ(snapshot.scenes.size(), 1u); if (snapshot.scenes.empty()) return;
            AUREA_CHECK_EQ(snapshot.scenes[0].blurFrames.size(), 16u);
        }
    }
}

AUREA_TEST(MotionBlur, NestedExposuresShareOneBudgetAndResetForTheNextFrame) {
    // Each child individually fits sixteen ~1.9 MiB morph uploads. They share
    // the same model asset, but their submitted uploads coexist at the fence.
    MorphExposureFixture f(32000);
    f.wrap_in_parent(2);
    FrameSnapshot snapshot; f.prepare(snapshot, true);
    // 1.1.4 (P0-1): o segundo filho ficou sem orçamento — sai sem desfoque e
    // avisado, em vez de o quadro (e o export inteiro, em todo degrau) falhar.
    AUREA_CHECK(!f.renderer.take_incomplete());
    AUREA_CHECK(!f.renderer.take_memory_short());
    AUREA_CHECK_EQ(f.renderer.take_reductions() & Renderer::kReducedMotionBlur, Renderer::kReducedMotionBlur);
    AUREA_CHECK_EQ(snapshot.nested.size(), 2u); if (snapshot.nested.size() != 2) return;
    AUREA_CHECK_EQ(snapshot.nested[0]->scenes.size(), 1u);
    AUREA_CHECK_EQ(snapshot.nested[1]->scenes.size(), 1u);
    if (snapshot.nested[0]->scenes.empty() || snapshot.nested[1]->scenes.empty()) return;
    AUREA_CHECK_EQ(snapshot.nested[0]->scenes[0].blurFrames.size(), 16u);
    AUREA_CHECK(snapshot.nested[1]->scenes[0].blurFrames.empty());
    f.comp->layer(f.comp->order().at(1))->visible = false;
    f.prepare(snapshot, true);
    AUREA_CHECK(!f.renderer.take_incomplete());
    AUREA_CHECK_EQ(snapshot.nested.size(), 1u); if (snapshot.nested.empty()) return;
    AUREA_CHECK_EQ(snapshot.nested[0]->scenes[0].blurFrames.size(), 16u);
}

AUREA_TEST(MotionBlur, GlyphAndModelExposuresUseTheSameFrameAllowance) {
    MorphExposureFixture f(32000);
    const auto textId = f.add_text(2000, true);
    AUREA_CHECK(text::FontManager::instance().font_for(f.comp->layer(textId)->text) != nullptr);
    FrameSnapshot snapshot; f.prepare(snapshot, true);
    AUREA_CHECK(!f.renderer.take_incomplete());
    AUREA_CHECK_EQ(f.renderer.take_reductions(), 0u);
    AUREA_CHECK(snapshot.glyphs.size() >= 2000u * 16u);
    AUREA_CHECK_EQ(snapshot.scenes.size(), 1u); if (snapshot.scenes.empty()) return;
    // O texto gastou parte do orçamento do quadro: o modelo fica com menos de 16.
    AUREA_CHECK_EQ(snapshot.scenes[0].blurFrames.size(), 16u);
    f.comp->layer(textId)->visible = false;
    f.prepare(snapshot, true);
    AUREA_CHECK(!f.renderer.take_incomplete());
    AUREA_CHECK_EQ(snapshot.scenes[0].blurFrames.size(), 16u);
}

AUREA_TEST(MotionBlur, NoGlyphSetIsAllocatedWhenTheRemainingAllowanceIsTooSmall) {
    MorphExposureFixture f(32000);
    f.wrap_in_parent(1);
    const auto textId = f.add_text(20000, false); // One set exceeds the child's remaining allowance.
    AUREA_CHECK(text::FontManager::instance().font_for(f.comp->layer(textId)->text) != nullptr);
    FrameSnapshot snapshot; f.prepare(snapshot, true);
    // 0.3.2: o texto parado sai (um conjunto de glifos, sem desfoque) em vez de
    // o quadro ficar incompleto; texto sem desfoque não é "redução".
    AUREA_CHECK(f.renderer.take_incomplete());
    AUREA_CHECK(f.renderer.take_memory_short());
    AUREA_CHECK((f.renderer.take_reductions() & Renderer::kReducedMotionBlur) == 0);
    AUREA_CHECK(snapshot.glyphs.empty());
    AUREA_CHECK_EQ(snapshot.nested.size(), 1u); if (snapshot.nested.empty()) return;
    AUREA_CHECK_EQ(snapshot.nested[0]->scenes[0].blurFrames.size(), 16u);
}

AUREA_TEST(MotionBlur, DenseTimelineKeepsTopmostActiveCameraAtEachShutterSample) {
    MorphExposureFixture f(4);
    const auto older = f.comp->add_layer(LayerKind::Camera, "first camera");
    const auto newer = f.comp->add_layer(LayerKind::Camera, "second camera");
    f.comp->layer(older)->transform.position = Vec3{120, 90, -700};
    f.comp->layer(older)->end = FrameIndex{30};
    f.comp->layer(newer)->transform.position = Vec3{200, 90, -700};
    f.comp->layer(newer)->start = FrameIndex{15};
    f.comp->layer(newer)->end = FrameIndex{30};
    for (u32 i = 0; i < 4096; ++i) {
        const auto id = f.comp->add_layer(LayerKind::Null, "inactive layer");
        AUREA_CHECK(id.valid());
        if (!id.valid()) return;
        f.comp->layer(id)->visible = false;
    }
    f.comp->set_duration(FrameIndex{30});
    auto& blur = f.comp->motion_blur();
    blur.shutterAngle = 720;
    blur.shutterPhase = -360;
    FrameSnapshot snapshot;
    f.prepare(snapshot, true);
    AUREA_CHECK(!f.renderer.take_incomplete());
    AUREA_CHECK_EQ(snapshot.scenes.size(), 1u);
    if (snapshot.scenes.empty()) return;
    const auto& samples = snapshot.scenes[0].blurFrames;
    AUREA_CHECK(samples.size() >= 16);
    u32 first = 0, second = 0;
    for (const auto& sample : samples) {
        const bool firstCamera = sample.subFrame < -0.5;
        ++(firstCamera ? first : second);
        AUREA_CHECK_NEAR(sample.camera.position.x, firstCamera ? 120 : 200, 0.001);
    }
    AUREA_CHECK(first > 0 && second > 0);

    f.comp->layer(newer)->visible = false;
    f.prepare(snapshot, true);
    AUREA_CHECK(!f.renderer.take_incomplete());
    AUREA_CHECK_EQ(snapshot.scenes.size(), 1u);
    if (snapshot.scenes.empty()) return;
    AUREA_CHECK(snapshot.scenes[0].blurFrames.size() >= 16);
    for (const auto& sample : snapshot.scenes[0].blurFrames)
        AUREA_CHECK_NEAR(sample.camera.position.x, 120, 0.001);
}

AUREA_TEST(MotionBlur, NonFiniteAmountKeepsTheCenterCameraDuringAnotherModelsExposure) {
    MorphExposureFixture f(4);
    const auto moving = f.comp->order().at(0);
    const auto sharp = f.comp->add_layer(LayerKind::Model3D, "invalid amount");
    f.comp->layer(sharp)->model = f.comp->layer(moving)->model;
    f.comp->layer(sharp)->transform = f.comp->layer(moving)->transform;
    f.comp->layer(sharp)->threeD = true;
    f.comp->layer(sharp)->motionBlur = true;
    f.comp->layer(sharp)->transform.motionBlurAmount = 0;
    const auto cameraId = f.comp->add_layer(LayerKind::Camera, "animated camera");
    auto* camera = f.comp->layer(cameraId);
    camera->transform.position = Vec3{160, 90, -1000};
    auto& focal = camera->tracks.get_or_create(TrackProperty::FocalLength);
    focal.set(FrameIndex{0}, 24); focal.set(FrameIndex{30}, 72);
    FrameSnapshot snapshot; f.prepare(snapshot, true);
    AUREA_CHECK(!f.renderer.take_incomplete());
    AUREA_CHECK_EQ(snapshot.scenes.size(), 1u); if (snapshot.scenes.empty()) return;
    const auto& frames = snapshot.scenes[0].blurFrames;
    AUREA_CHECK(frames.size() >= 16); if (frames.empty()) return;
    const auto findSharp = [&](const scene3d::SceneFrame& frame) -> const scene3d::SceneInstance* {
        for (const auto& instance : frame.instances) if (instance.layerKey == sharp.pack()) return &instance;
        return nullptr;
    };
    const auto* center = findSharp(frames.front());
    AUREA_CHECK(center != nullptr); if (!center) return;
    const Mat4 expected = center->sampleViewProj;
    for (f32 amount : {std::numeric_limits<f32>::quiet_NaN(), std::numeric_limits<f32>::infinity(), -std::numeric_limits<f32>::infinity()}) {
        f.comp->layer(sharp)->transform.motionBlurAmount = amount;
        f.prepare(snapshot, true);
        AUREA_CHECK(!f.renderer.take_incomplete());
        AUREA_CHECK(!snapshot.scenes[0].blurFrames.empty());
        for (const auto& frame : snapshot.scenes[0].blurFrames) {
            const auto* instance = findSharp(frame);
            AUREA_CHECK(instance != nullptr); if (!instance) continue;
            AUREA_CHECK(instance->cameraOverride);
            for (u32 c = 0; c < 4; ++c) {
                const auto& a = instance->sampleViewProj.col[c];
                const auto& b = expected.col[c];
                AUREA_CHECK(std::isfinite(a.x) && std::isfinite(a.y) && std::isfinite(a.z) && std::isfinite(a.w));
                AUREA_CHECK_NEAR(a.x, b.x, .00001); AUREA_CHECK_NEAR(a.y, b.y, .00001);
                AUREA_CHECK_NEAR(a.z, b.z, .00001); AUREA_CHECK_NEAR(a.w, b.w, .00001);
            }
        }
    }
}
