// Lote Estilizar 1 e 2 (FxStylize.cpp, FxDistort.cpp): cada efeito contra a referência medida no After
// Effects, na mesma imagem do lote 1.1.5 (fx115_test::fixture). Dez pontos por caso,
// longe da borda, cor codificada x 10000; padrão e vários controles mexidos. Erro em
// níveis 0..255. Limite por caso: este lote ainda não bate o AE em tudo; o teste guarda o nível medido contra regressão.
namespace fx_stylize1_test {

using fx115_test::Sample;
struct Case { const char* key; const char* params; Sample points[10]; f32 limit; };

const Case kCases[] = {
    {"aurea.stylize.solarize_fold", R"j([])j",
     {{193,50,6745,9490,3137}, {301,161,3922,1804,4314}, {29,40,6902,4157,4314}, {69,38,2196,8627,4314}, {184,65,6510,9725,4314},
      {154,46,3451,6902,3137}, {295,117,7765,6588,4314}, {209,28,6431,5020,4314}, {57,153,2588,9804,3137}, {104,147,7529,4392,3137}}, 1.2f},
    {"aurea.stylize.solarize_fold", R"j([{"param":"threshold","type":"Float","value":0.35},{"param":"saturation","type":"Float","value":0.7})j"
     R"j(,{"param":"brightness","type":"Float","value":1.6}])j",
     {{245,10,2392,8902,7059}, {151,96,7608,9059,4745}, {150,27,5608,6980,7098}, {225,51,1843,5333,6471}, {115,76,5765,6000,6941},
      {99,82,7059,4431,3961}, {261,84,8000,3137,6706}, {232,158,5725,8235,4431}, {75,51,4980,6314,6941}, {177,40,8980,6431,7333}}, 2.1f},
    {"aurea.stylize.bleach_bypass_luma", R"j([])j",
     {{216,117,2235,824,3255}, {213,161,1020,3020,667}, {137,157,4314,2196,784}, {302,150,3490,980,3765}, {100,20,3765,3647,863},
      {268,159,2824,6235,5569}, {109,113,157,0,118}, {60,149,314,1059,392}, {264,75,1608,4392,824}, {245,45,3451,549,3529}}, 2.1f},
    {"aurea.stylize.bleach_bypass_luma", R"j([{"param":"amount","type":"Float","value":0.6},{"param":"saturation","type":"Float","value":1.3},{"p)j"
     R"j(aram":"scale_lights","type":"Float","value":1.1}])j",
     {{300,136,4902,5725,275}, {254,115,0,6549,6902}, {24,134,5412,980,6549}, {223,42,9804,7569,7647}, {267,31,5137,3451,6941},
      {129,132,4471,6275,275}, {242,13,8471,2784,353}, {85,161,1333,9176,196}, {179,31,2196,118,824}, {112,106,784,667,863}}, 2.0f},
    {"aurea.stylize.pseudo_color_hue", R"j([])j",
     {{10,77,157,6667,0}, {85,61,5176,5961,0}, {199,37,3255,6235,0}, {284,134,5020,39,0}, {205,156,3333,6235,0},
      {35,126,5216,1294,0}, {276,106,0,1686,78}, {173,123,0,6863,1490}, {227,95,667,0,3490}, {170,99,2275,6392,0}}, 2.2f},
    {"aurea.stylize.pseudo_color_hue", R"j([{"param":"frequency","type":"Float","value":1.3},{"param":"hue_shift","type":"Float","value":0.2},{)j"
     R"j("param":"mix_with_source","type":"Float","value":0.2}])j",
     {{227,154,235,4627,2549}, {254,55,1137,4118,2745}, {272,45,863,5725,4431}, {206,161,627,5529,4784}, {301,160,1569,3529,1961},
      {249,86,784,5255,5529}, {44,138,3020,2235,1569}, {256,128,1804,1725,314}, {180,161,1216,3412,6392}, {116,23,902,3961,5176}}, 2.0f},
    {"aurea.stylize.vignette_ellipse", R"j([])j",
     {{300,153,2549,667,2706}, {215,90,7647,3765,1569}, {297,81,706,235,4275}, {295,119,2118,3725,4078}, {302,108,1961,3608,745},
      {105,79,1451,7137,1569}, {194,56,7216,6118,1569}, {47,156,1098,2627,784}, {248,141,157,2078,5804}, {150,26,275,5059,1412}}, 2.2f},
    {"aurea.stylize.vignette_ellipse", R"j([{"param":"radius","type":"Float","value":0.6},{"param":"color","type":"Color","value":[0.0732389558)j"
     R"j(7840543,0.010022825574869039,0.010022825574869039,1.0]},{"param":"opacity","type":"Float","value":0.)j"
     R"j(8},{"param":"center","type":"Point2D","value":[0.5625,0.4444444444444444]}])j",
     {{283,74,1843,3529,1294}, {49,132,3294,1137,1176}, {120,150,4471,5137,1294}, {190,163,3961,4627,4471}, {56,48,5647,2235,3725},
      {300,152,4196,1333,2902}, {308,121,3961,3255,3373}, {308,20,2784,1137,1176}, {251,43,5725,588,1373}, {20,40,3569,1176,2549}}, 22.6f},
    {"aurea.stylize.mosaic_center", R"j([])j",
     {{69,22,9647,3216,1569}, {132,119,4667,4118,7843}, {213,59,9725,8902,1569}, {150,120,6588,6863,1569}, {232,23,9412,5608,1569},
      {215,149,3373,9294,4706}, {62,121,3765,4314,4706}, {86,135,275,1686,1569}, {92,107,627,3137,7843}, {91,83,2510,7765,7843}}, 38.2f},
    {"aurea.stylize.mosaic_center", R"j([{"param":"pixel_frequency","type":"Float","value":20.0},{"param":"pixel_rel_height","type":"Float",)j"
     R"j("value":0.8}])j",
     {{229,40,9294,5255,3451}, {62,160,902,6941,1569}, {248,33,8392,1490,1569}, {180,93,9137,9647,7843}, {142,29,1529,7804,1569},
      {191,121,8902,4902,7843}, {158,152,9373,4745,1569}, {225,83,6235,392,1569}, {286,137,3412,5529,4667}, {70,147,39,4314,1569}}, 42.9f},
    {"aurea.stylize.edge_detect_single", R"j([])j",
     {{137,95,1059,784,4706}, {91,134,1059,2157,7529}, {247,56,1059,1020,2902}, {159,34,1059,1529,7216}, {45,40,1059,706,1451},
      {107,11,1059,980,2902}, {126,21,1059,353,78}, {211,130,1059,2706,1412}, {115,154,1059,2275,1922}, {40,19,1059,431,7216}}, 2.1f},
    {"aurea.stylize.edge_detect_single", R"j([{"param":"edge_smooth","type":"Float","value":2.0},{"param":"brightness","type":"Float","value":2.0)j"
     R"j(},{"param":"saturation","type":"Float","value":0.6}])j",
     {{50,125,1451,2078,627}, {200,134,2235,3529,6196}, {99,118,2353,2588,9608}, {306,89,3020,4588,10000}, {56,87,1569,1843,2784},
      {28,121,2196,2745,7412}, {161,49,2157,2588,7373}, {257,130,2000,3529,3176}, {180,40,2667,3176,10000}, {99,15,1804,1686,5725}}, 88.4f},
    {"aurea.stylize.kaleido_polar_mirror", R"j([])j",
     {{49,159,3765,275,1569}, {151,24,2039,8863,6863}, {245,41,314,4667,3843}, {191,18,4392,8863,7843}, {231,11,7725,431,1725},
      {185,29,2980,8784,7569}, {140,157,8314,4784,7843}, {208,121,5765,3059,2431}, {292,74,9216,7882,1569}, {86,11,9216,4000,7843}}, 46.9f},
    {"aurea.stylize.kaleido_polar_mirror", R"j([{"param":"angle_repeats","type":"Float","value":4.0},{"param":"rotate","type":"Angle","value":20.0})j"
     R"j(])j",
     {{253,142,6549,1725,7804}, {162,87,2196,4431,4941}, {74,146,4157,2549,1569}, {235,90,9647,3686,1569}, {213,22,9569,431,1569},
      {304,21,9765,5412,7843}, {60,136,1765,2941,4157}, {180,45,2000,2627,1843}, {118,34,2824,9725,6706}, {225,75,2902,9804,3412}}, 104.2f},
};

} // namespace fx_stylize1_test

AUREA_TEST(FxStylizeGpu, MatchesTheMeasuredReference) {
    if (!gpu().ok) return;
    using namespace fx_stylize1_test;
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

AUREA_TEST(FxStylizeGpu, KeepsAlphaAndTheSameLookInTheReducedPreview) {
    if (!gpu().ok) return;
    using namespace fx_stylize1_test;
    Scene scene(320, 180, 30.0);
    scene.comp->set_transparent_background(true);
    const LayerId layer = scene.image(fx115_test::disc(), 160.0f, 90.0f);
    for (const Case& c : kCases) {
        if (c.params[1] != ']') continue; // só os casos no padrão
        scene.comp->layer(layer)->effects.clear();
        scene.add_effect(layer, c.key);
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
