AUREA_TEST(Gpu, AureaMoshTracksMotionWithoutChangingStaticFrames) {
    AUREA_REQUIRE_GPU();
    Scene scene(96, 72, 30.0);
    SyntheticConfig source;
    source.width = 96;
    source.height = 72;
    source.pattern = SyntheticPattern::FastSquare;
    source.frameCount = 120;
    const LayerId video = scene.video(source, 48, 36);
    const FrameIndex frame{18};
    const FloatImage clean = scene.render(frame, 1, true);
    EffectInstance& mosh = scene.add_effect(video, "aurea.glitch.aurea_mosh");
    const FloatImage past = render_with_temporal_neighbors(scene, frame, true);
    AUREA_CHECK_MSG(max_diff(clean, past) > 0.025f, "moving pixels should carry a trail");
    const FloatImage preview = render_with_temporal_neighbors(scene, frame);
    AUREA_CHECK_MSG(max_diff(past, preview) < 0.02f, "preview and export use the same motion samples");
    (void)scene.render(FrameIndex{36}, 1, true);
    const FloatImage afterSeek = render_with_temporal_neighbors(scene, frame, true);
    AUREA_CHECK_MSG(max_diff(past, afterSeek) < 0.02f, "the motion samples are independent of seek order");

    const ParameterRegistry* params = gpu().effects.params(mosh.type);
    AUREA_CHECK(params != nullptr);
    mosh.params[params->find("frame_offset")].constant = ParamValue::scalar(-4.0f);
    const FloatImage future = render_with_temporal_neighbors(scene, frame, true);
    AUREA_CHECK_MSG(max_diff(past, future) > 0.02f, "negative offset samples future frames");
    mosh.params[params->find("amount")].constant = ParamValue::scalar(0.0f);
    AUREA_CHECK_MSG(max_diff(clean, scene.render(frame, 1, true)) < 1e-4f, "zero intensity bypasses the effect");

    Scene staticScene(96, 72, 30.0);
    source.pattern = SyntheticPattern::Quadrants;
    const LayerId staticVideo = staticScene.video(source, 48, 36);
    const FloatImage staticClean = staticScene.render(frame, 1, true);
    staticScene.add_effect(staticVideo, "aurea.glitch.aurea_mosh");
    AUREA_CHECK_MSG(max_diff(staticClean, render_with_temporal_neighbors(staticScene, frame, true)) < 1e-4f,
                    "identical frames must never acquire a synthetic trail");
}

AUREA_TEST(Gpu, AureaMoshReceivesTheAdjustmentBackdropAcrossTime) {
    AUREA_REQUIRE_GPU();
    Scene scene(96, 72, 30.0);
    SyntheticConfig source;
    source.width = 96;
    source.height = 72;
    source.pattern = SyntheticPattern::FastSquare;
    source.frameCount = 120;
    (void)scene.video(source, 48, 36);
    const FrameIndex frame{18};
    const FloatImage clean = scene.render(frame, 1, true);
    const LayerId adjustment = scene.comp->add_layer(LayerKind::Adjustment, "motion trail");
    scene.comp->layer(adjustment)->adjustment = true;
    scene.add_effect(adjustment, "aurea.glitch.aurea_mosh");
    const FloatImage graded = render_with_temporal_neighbors(scene, frame, true);
    AUREA_CHECK_MSG(max_diff(clean, graded) > 0.025f, "adjustment layers expose the moving backdrop");
}

AUREA_TEST(Gpu, TemporalGlitchCatalogPreviewsUseTheEffects) {
    AUREA_REQUIRE_GPU();
    Gpu& g = gpu();
    constexpr u32 width = 112, height = 72, frames = 12;
    std::vector<u8> demo, clean;
    EffectPreviewSequenceInfo info;
    const Status plain = g.renderer.render_effect_preview_sequence(g.effects,
        effect_type_id(effect_keys::kCheckboxControl), width, height, frames, EffectPreviewScene::Shapes, clean);
    AUREA_CHECK(plain.ok());
    for (const char* key : {"aurea.glitch.aurea_mosh", "aurea.stylize.pixel_galatic"}) {
        const Status actual = g.renderer.render_effect_preview_sequence(g.effects,
            effect_type_id(key), width, height, frames, EffectPreviewScene::Shapes, demo, &info);
        AUREA_CHECK_MSG(actual.ok(), key);
        AUREA_CHECK(info.temporal && info.moving);
        AUREA_CHECK_EQ(demo.size(), clean.size());
        AUREA_CHECK(demo != clean);
    }
}
