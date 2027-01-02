// Bend (2.0.0): arco medido contra a geometria, mistura, região de saída e estabilidade.
AUREA_TEST(BendGpu, TheArcLandsWhereTheGeometrySays) {
    AUREA_REQUIRE_GPU();
    // Barra branca de 120 x 8 no centro: com 180 graus o meio fica no lugar e as pontas descem um diâmetro.
    Scene scene(240, 240);
    scene.comp->set_transparent_background(true);
    const auto id = scene.image(uniform_image(120, 8, 255, 255, 255), 120, 120);
    auto& fx = scene.add_effect(id, "aurea.distort.bend_arc");
    fx.params[0].constant.v[0] = 180.0f;
    const auto down = scene.render();
    const f32 radius = 120.0f / 3.14159265f;
    const auto alpha = [](const FloatImage& im, f32 x, f32 y) { return im.at(static_cast<u32>(x), static_cast<u32>(y))[3]; };
    AUREA_CHECK_NEAR(alpha(down, 120, 120), 1.0f, 0.02f);
    AUREA_CHECK_NEAR(alpha(down, 120 + radius, 119 + radius), 1.0f, 0.05f);
    AUREA_CHECK_NEAR(alpha(down, 120 - radius, 119 + radius), 1.0f, 0.05f);
    AUREA_CHECK_NEAR(alpha(down, 120 + 50, 120), 0.0f, 0.01f);          // a ponta saiu do lugar
    AUREA_CHECK_NEAR(alpha(down, 120, 120 + radius), 0.0f, 0.01f);      // o miolo do arco é vazio
    fx.params[0].constant.v[0] = -180.0f;
    AUREA_CHECK_NEAR(alpha(scene.render(), 120 + radius, 121 - radius), 1.0f, 0.05f);
    // A área é a da barra: nada dobra nem some (o lado de dentro encolhe o que o de fora estica).
    f32 area = 0;
    for (usize i = 3; i < down.px.size(); i += 4) area += down.px[i];
    AUREA_CHECK_NEAR(area, 960.0f, 24.0f);
}

AUREA_TEST(BendGpu, MixZeroSmallAnglesAndExtremesAreStable) {
    AUREA_REQUIRE_GPU();
    Scene scene(192, 144);
    scene.comp->set_transparent_background(true);
    const auto id = scene.image(reference_image(96, 64), 96, 72);
    const auto original = scene.render();
    auto& fx = scene.add_effect(id, "aurea.distort.bend_arc");
    AUREA_CHECK(surface_difference(original, scene.render()) > 0.1f);   // já chega curvando
    fx.params[4].constant.v[0] = 0.0f;
    AUREA_CHECK_NEAR(surface_difference(original, scene.render()), 0, 0);
    fx.params[4].constant.v[0] = 100.0f;
    fx.params[0].constant.v[0] = 0.0f;
    AUREA_CHECK_NEAR(surface_difference(original, scene.render()), 0, 0);
    // Ângulo minúsculo = raio enorme: a imagem não pode pular nem tremer.
    fx.params[0].constant.v[0] = 0.02f;
    f64 sum = 0;
    const auto near = scene.render();
    for (usize i = 0; i < near.px.size(); ++i) sum += std::fabs(near.px[i] - original.px[i]);
    AUREA_CHECK(sum / static_cast<f64>(near.px.size()) < 0.004);
    for (const f32 angle : {-360.0f, -95.0f, 30.0f, 270.0f, 360.0f})
        for (const f32 direction : {0.0f, 37.0f, 90.0f})
            for (const f32 range : {1.0f, 40.0f, 200.0f}) {
                fx.params[0].constant.v[0] = angle;
                fx.params[1].constant.v[0] = direction;
                fx.params[3].constant.v[0] = range;
                const auto image = scene.render();
                u32 invalid = 0, visible = 0;
                for (usize i = 0; i < image.px.size(); i += 4) {
                    const f32 a = image.px[i + 3];
                    invalid += !std::isfinite(a) || a < -0.001f || a > 1.001f;
                    for (u32 c = 0; c < 3; ++c) invalid += !std::isfinite(image.px[i + c]) || image.px[i + c] < -0.001f || image.px[i + c] > a + 0.01f;
                    visible += a > 0.01f;
                }
                AUREA_CHECK_EQ(invalid, 0u);
                AUREA_CHECK(visible > 200u);
            }
}

AUREA_TEST(BendGpu, TwirlEdgesMirrorFillsTheCorners) {
    AUREA_REQUIRE_GPU();
    Scene scene(128, 96);
    scene.comp->set_transparent_background(true);
    const auto id = scene.image(uniform_image(128, 96, 200, 120, 40), 64, 48);
    auto& fx = scene.add_effect(id, "aurea.distort.swirl");
    fx.params[1].constant.v[0] = 200.0f;
    fx.params[2].constant.v[0] = 140.0f;
    const auto holes = [&] {
        const auto image = scene.render();
        u32 n = 0;
        for (usize i = 3; i < image.px.size(); i += 4) n += image.px[i] < 0.5f;
        return n;
    };
    AUREA_CHECK(holes() > 200u);
    fx.params[4].constant = ParamValue::scalar(1.0f);
    AUREA_CHECK_EQ(holes(), 0u);
    fx.params[4].constant = ParamValue::scalar(2.0f);
    AUREA_CHECK_EQ(holes(), 0u);
}
