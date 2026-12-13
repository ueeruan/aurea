// Lote Renderizar 1 (gradientes, grade e forma): cada efeito contra a referência medida no After
// Effects, na mesma imagem do lote 1.1.5 (fx115_test::fixture). Dez pontos por caso,
// longe da borda, cor codificada x 10000; padrão e vários controles mexidos. Erro em
// níveis 0..255. Limite por caso: este lote ainda não bate o AE em tudo; o teste guarda o nível medido contra regressão.
namespace fx_render1_test {

using fx115_test::Sample;
struct Case { const char* key; const char* params; Sample points[10]; f32 limit; };

const Case kCases[] = {
    {"aurea.generate.gradient_linear_two", R"j([{"param":"start","type":"Point2D","value":[0.15625,0.16666666666666666]},{"param":"end","type":"Poi)j"
     R"j(nt2D","value":[0.84375,0.8333333333333334]},{"param":"start_color","type":"Color","value":[1.0,0.214)j"
     R"j(04114048223255,0.0,1.0]},{"param":"end_color","type":"Color","value":[0.0,0.033104766570885055,0.603)j"
     R"j(8273388553378,1.0]}])j",
     {{193,50,4588,3373,4314}, {301,161,0,2000,8000}, {29,40,10000,5020,0}, {69,38,9176,4745,667}, {184,65,4627,3373,4314},
      {154,46,6039,3804,3176}, {295,117,0,2000,8000}, {209,28,4431,3333,4431}, {57,153,7373,4235,2078}, {104,147,5843,3765,3333}}, 1.79f},
    {"aurea.generate.gradient_linear_two", R"j([{"param":"combine","type":"Enum","value":1},{"param":"smooth_curve","type":"Float","value":1.0}])j",
     {{245,10,9608,3176,1569}, {151,96,2275,1255,3373}, {150,27,196,5490,1529}, {225,51,8353,5608,1373}, {115,76,314,4039,980},
      {99,82,1098,4314,4549}, {261,84,1490,4824,863}, {232,158,0,0,0}, {75,51,6275,5216,1373}, {177,40,3725,667,1451}}, 2.22f},
    {"aurea.generate.gradient_radial_ellipse", R"j([{"param":"inner_radius","type":"Float","value":20.0},{"param":"outer_radius","type":"Float","value")j"
     R"j(:150.0},{"param":"rel_height","type":"Float","value":1.0}])j",
     {{216,117,6706,6706,6706}, {213,161,4667,4667,4667}, {137,157,6078,6078,6078}, {302,150,0,0,0}, {100,20,4510,4510,4510},
      {268,159,1608,1608,1608}, {109,113,7255,7255,7255}, {60,149,2627,2627,2627}, {264,75,3412,3412,3412}, {245,45,4118,4118,4118}}, 1.62f},
    {"aurea.generate.gradient_radial_ellipse", R"j([{"param":"inner_radius","type":"Float","value":10.0},{"param":"outer_radius","type":"Float","value")j"
     R"j(:120.0},{"param":"rel_width","type":"Float","value":1.5},{"param":"rotate","type":"Angle","value":30)j"
     R"j(.0},{"param":"combine","type":"Enum","value":3}])j",
     {{300,136,6549,7216,2745}, {254,115,5020,8627,8824}, {24,134,6667,2078,7843}, {223,42,9647,8235,8275}, {267,31,6157,4588,7843},
      {129,132,7608,8510,5451}, {242,13,9490,3961,1569}, {85,161,2627,9804,1569}, {179,31,5804,3882,4549}, {112,106,6510,6431,6549}}, 2.08f},
    {"aurea.generate.grid_lines_plane", R"j([{"param":"combine","type":"Enum","value":0},{"param":"boxes_x","type":"Float","value":8.0},{"param")j"
     R"j(:"boxes_y","type":"Float","value":6.0},{"param":"grid_size","type":"Float","value":900.0},{"param":")j"
     R"j(line_width","type":"Float","value":3.0}])j",
     {{10,77,7216,5843,7843}, {85,61,5216,8039,1569}, {199,37,6314,5569,7843}, {284,134,3922,6980,1569}, {205,156,3647,9569,1569},
      {35,126,6000,3725,7843}, {276,106,6863,7412,7137}, {173,123,10000,6863,1569}, {227,95,5843,392,7843}, {170,99,8941,8706,5961}}, 19.07f},
    {"aurea.generate.shape_star_polygon", R"j([{"param":"combine","type":"Enum","value":0},{"param":"size","type":"Float","value":70.0},{"param":")j"
     R"j(roundness","type":"Float","value":0.0},{"param":"pointiness","type":"Float","value":0.5}])j",
     {{215,90,10000,10000,10000}, {105,79,10000,10000,10000}, {194,56,10000,10000,10000}, {132,119,10000,10000,10000}, {213,59,10000,10000,10000},
      {150,120,10000,10000,10000}, {92,107,10000,10000,10000}, {91,83,10000,10000,10000}, {180,93,10000,10000,10000}, {191,121,10000,10000,10000}}, 1.0f},
    {"aurea.generate.shape_star_polygon", R"j([{"param":"size","type":"Float","value":60.0},{"param":"points","type":"Float","value":6.0},{"param")j"
     R"j(:"roundness","type":"Float","value":0.3},{"param":"blur","type":"Float","value":6.0}])j",
     {{158,152,9569,3098,8157}, {225,83,10000,10000,10000}, {286,137,4392,8510,7843}, {70,147,235,4157,1569}, {137,95,10000,10000,10000},
      {91,134,1216,2627,1569}, {247,56,6549,431,7843}, {159,34,9529,9647,9882}, {45,40,8431,2784,1569}, {107,11,6549,7098,7843}}, 15.73f},
};

} // namespace fx_render1_test

AUREA_TEST(FxRender1Gpu, MatchesTheMeasuredReference) {
    if (!gpu().ok) return;
    using namespace fx_render1_test;
    Scene scene(320, 180, 30.0);
    scene.comp->set_transparent_background(true);
    const LayerId layer = scene.image(fx115_test::fixture(), 160.0f, 90.0f);
    for (const Case& c : kCases) {
        const ParameterRegistry* registry = gpu().effects.params(gpu().effects.find_key(c.key));
        AUREA_CHECK_MSG(registry != nullptr, c.key);
        if (!registry) continue;
        scene.comp->layer(layer)->effects.clear();
        EffectInstance& effect = scene.add_effect(layer, c.key);
        json::Value params;
        AUREA_CHECK(json::parse(c.params, params));
        const std::string error = sapphire_oracle_test::apply_parameters(params, *registry, effect);
        AUREA_CHECK_MSG(error.empty(), error.c_str());
        const FloatImage image = scene.render(FrameIndex{0}, 1, true);
        AUREA_CHECK(all_finite(image));
        f32 mean = 0.0f, worst = 0.0f;
        for (const Sample& s : c.points) {
            const f32* px = image.at(s.x, s.y);
            const u16 want[3] = {s.r, s.g, s.b};
            for (u32 i = 0; i < 3; ++i) {
                const f32 d = 255.0f * std::abs(Color::linear_to_srgb(std::clamp(px[i], 0.0f, 1.0f)) - static_cast<f32>(want[i]) * 1e-4f);
                mean += d / 30.0f;
                worst = std::max(worst, d);
            }
        }
        std::printf("\n      %-36s %s medio %.3f maximo %.3f", c.key, c.params[1] == ']' ? "padrao" : "tudo  ", mean, worst);
        AUREA_CHECK_MSG(worst < c.limit, c.key); // limite = pior medido × 1,3 + 1 (LOTE_*.md)
    }
    std::printf("\n      ");
}

AUREA_TEST(FxRender1Gpu, KeepsAlphaAndTheSameLookInTheReducedPreview) {
    if (!gpu().ok) return;
    using namespace fx_render1_test;
    Scene scene(320, 180, 30.0);
    scene.comp->set_transparent_background(true);
    const LayerId layer = scene.image(fx115_test::disc(), 160.0f, 90.0f);
    for (const Case& c : kCases) {
        scene.comp->layer(layer)->effects.clear();
        EffectInstance& effect = scene.add_effect(layer, c.key);
        json::Value params;
        AUREA_CHECK(json::parse(c.params, params));
        AUREA_CHECK(sapphire_oracle_test::apply_parameters(params, *gpu().effects.params(gpu().effects.find_key(c.key)), effect).empty());
        const FloatImage full = scene.render(FrameIndex{0}, 1, true), half = scene.render(FrameIndex{0}, 2);
        AUREA_CHECK(all_finite(full) && all_finite(half));
        bool premultiplied = true;
        for (usize p = 0; p < full.px.size(); p += 4)
            for (u32 k = 0; k < 3; ++k) premultiplied = premultiplied && full.px[p + k] >= -1e-4f && full.px[p + k] <= full.px[p + 3] + 2e-3f;
        AUREA_CHECK_MSG(premultiplied, c.key);
        f64 diff = 0.0;
        for (u32 y = 0; y < half.height; ++y)
            for (u32 x = 0; x < half.width; ++x)
                for (u32 k = 0; k < 4; ++k) {
                    const f32 want = 0.25f * (full.at(2 * x, 2 * y)[k] + full.at(2 * x + 1, 2 * y)[k] + full.at(2 * x, 2 * y + 1)[k] + full.at(2 * x + 1, 2 * y + 1)[k]);
                    diff += std::abs(want - half.at(x, y)[k]);
                }
        diff *= 255.0 / (half.width * half.height * 4.0);
        std::printf("\n      %-36s metade da resolucao: diferenca %.2f", c.key, diff);
        AUREA_CHECK_MSG(diff < 4.0, c.key);
    }
    std::printf("\n      ");
}
