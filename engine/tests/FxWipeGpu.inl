// Lote Transições 1 (cortinas e dissolução): cada efeito contra a referência medida no After
// Effects, na mesma imagem do lote 1.1.5 (fx115_test::fixture). Dez pontos por caso,
// longe da borda, cor codificada x 10000; padrão e vários controles mexidos. Erro em
// níveis 0..255. Limite por caso: este lote ainda não bate o AE em tudo; o teste guarda o nível medido contra regressão.
namespace fx_wipe_test {

using fx115_test::Sample;
struct Case { const char* key; const char* params; Sample points[10]; f32 limit; };

const Case kCases[] = {
    {"aurea.transition.wipe_circle_shape", R"j([{"param":"wipe_percent","type":"Float","value":40.0}])j",
     {{193,50,6627,5255,1569}, {301,161,0,0,0}, {29,40,0,0,0}, {69,38,8902,4314,7843}, {184,65,6745,4863,7843},
      {154,46,1725,3451,1569}, {295,117,0,0,0}, {209,28,6784,7490,7843}, {57,153,0,0,0}, {104,147,3765,7804,1569}}, 1.17f},
    {"aurea.transition.wipe_circle_shape", R"j([{"param":"wipe_percent","type":"Float","value":55.0},{"param":"border_width","type":"Float","value")j"
     R"j(:8.0},{"param":"rel_width","type":"Float","value":1.5},{"param":"rotate","type":"Angle","value":20.0)j"
     R"j(}])j",
     {{245,10,0,0,0}, {151,96,5294,2980,7843}, {150,27,4902,1961,549}, {115,76,510,6275,1569}, {99,82,1922,7412,7843},
      {261,84,0,0,0}, {232,158,0,0,0}, {75,51,7490,0,0}, {177,40,3961,745,1569}, {216,117,5412,2000,7843}}, 7.62f},
    {"aurea.transition.wipe_rectangle_shape", R"j([{"param":"wipe_percent","type":"Float","value":50.0},{"param":"angle","type":"Angle","value":20.0}])j",
     {{213,161,2314,6824,1569}, {302,150,0,0,0}, {100,20,6667,6510,1569}, {268,159,0,0,0}, {109,113,1686,235,1569},
      {60,149,0,0,0}, {300,136,0,0,0}, {254,115,0,0,0}, {24,134,0,0,0}, {223,42,9529,7804,7843}}, 1.17f},
    {"aurea.transition.wipe_clock_hands", R"j([{"param":"wipe_percent","type":"Float","value":35.0}])j",
     {{267,31,0,0,0}, {129,132,5529,7255,1569}, {242,13,0,0,0}, {85,161,2627,9804,1569}, {179,31,0,0,0},
      {112,106,1490,1333,1569}, {10,77,7216,5843,7843}, {85,61,5216,8039,1569}, {199,37,0,0,0}, {284,134,0,0,0}}, 1.12f},
    {"aurea.transition.wipe_clock_hands", R"j([{"param":"wipe_percent","type":"Float","value":60.0},{"param":"angle_close","type":"Angle","value":)j"
     R"j(90.0}])j",
     {{205,156,0,0,0}, {35,126,0,0,0}, {276,106,0,0,0}, {173,123,0,0,0}, {227,95,0,0,0},
      {170,99,0,0,0}, {227,154,0,0,0}, {254,55,0,0,0}, {272,45,0,0,0}, {301,160,0,0,0}}, 1.0f},
    {"aurea.transition.wipe_line_edge", R"j([{"param":"wipe_percent","type":"Float","value":50.0},{"param":"edge_softness","type":"Float","value)j"
     R"j(":10.0}])j",
     {{249,86,3961,5176,7843}, {44,138,0,0,0}, {256,128,157,3804,1569}, {180,161,0,0,0}, {116,23,4549,8745,1569},
      {300,153,7294,1922,7843}, {215,90,7647,3765,1569}, {297,81,1294,471,7843}, {295,119,4039,7176,7843}, {302,108,4000,7294,1569}}, 1.1f},
    {"aurea.transition.wipe_wedge_point", R"j([{"param":"wipe_percent","type":"Float","value":50.0}])j",
     {{105,79,0,0,0}, {194,56,7216,6118,1569}, {47,156,0,0,0}, {248,141,235,2824,7843}, {150,26,314,5608,1569},
      {283,74,902,5608,1569}, {49,132,0,0,0}, {190,163,4863,8157,7843}, {56,48,0,0,0}, {300,152,7216,2235,7843}}, 1.08f},
    {"aurea.transition.wipe_double_wedge", R"j([{"param":"wipe_percent","type":"Float","value":45.0}])j",
     {{308,121,0,0,0}, {20,40,0,0,0}, {69,22,9843,3373,1569}, {132,119,4863,4549,7843}, {213,59,9686,8824,7843},
      {150,120,7059,7882,7843}, {232,23,9098,6510,1569}, {215,149,3020,9922,7843}, {62,121,0,0,0}, {86,135,706,2353,7843}}, 1.13f},
    {"aurea.transition.wipe_four_wedges", R"j([{"param":"wipe_percent","type":"Float","value":50.0}])j",
     {{92,107,784,3608,7843}, {91,83,2784,8196,7843}, {229,40,9922,6314,7843}, {62,160,157,7451,7843}, {248,33,8235,1255,1569},
      {180,93,8471,8314,7843}, {142,29,1020,6824,1569}, {191,121,8039,3294,7843}, {158,152,9490,2078,7843}, {225,83,7020,2235,1569}}, 1.13f},
    {"aurea.transition.wipe_star_points", R"j([{"param":"wipe_percent","type":"Float","value":55.0},{"param":"points","type":"Float","value":6.0}])j",
     {{70,147,235,4157,1569}, {137,95,3569,314,1569}, {91,134,1216,2627,1569}, {247,56,6549,431,7843}, {159,34,1373,3412,7843},
      {45,40,8431,2784,1569}, {126,21,3529,9843,7843}, {211,130,4980,3804,1569}, {115,154,5608,8706,7843}, {40,19,6196,1333,7843}}, 1.17f},
    {"aurea.transition.wipe_checker_grid", R"j([{"param":"wipe_percent","type":"Float","value":50.0}])j",
     {{50,125,4314,3176,1569}, {200,134,5961,2078,1569}, {306,89,2980,5137,1569}, {161,49,0,0,0}, {257,130,431,2980,1569},
      {180,40,4314,1412,7843}, {99,15,7176,6196,7843}, {49,159,0,0,0}, {151,24,353,5490,1569}, {191,18,0,0,0}}, 1.08f},
    {"aurea.transition.wipe_stripes_band", R"j([{"param":"wipe_percent","type":"Float","value":40.0}])j",
     {{231,11,8039,7216,7843}, {185,29,4039,1765,1569}, {140,157,8784,3843,7843}, {292,74,157,2431,1569}, {86,11,9020,4627,1569},
      {253,142,0,0,0}, {162,87,5882,3490,7843}, {74,146,157,4196,1569}, {235,90,5294,1725,7843}, {304,21,2588,2941,1569}}, 1.12f},
    {"aurea.transition.wipe_dots_grid", R"j([{"param":"wipe_percent","type":"Float","value":50.0},{"param":"dots","type":"Enum","value":0}])j",
     {{158,51,0,0,0}, {115,136,4196,6196,1569}, {80,85,3922,9020,7843}, {122,169,0,0,0}, {88,25,7686,5333,7843},
      {242,57,0,0,0}, {57,151,0,0,0}, {77,133,0,0,0}, {126,79,0,0,0}, {260,74,0,0,0}}, 1.14f},
    {"aurea.transition.wipe_rings_band", R"j([{"param":"wipe_percent","type":"Float","value":50.0},{"param":"bulge","type":"Float","value":0.4}])j",
     {{70,100,3922,7216,7843}, {93,25,7098,5882,7843}, {259,102,1529,8706,1569}, {252,74,4549,4235,1569}, {302,114,0,0,0},
      {117,120,3176,2471,7843}, {31,57,8118,3765,1569}, {15,69,0,0,0}, {253,56,5843,2275,7843}, {248,49,6980,39,7843}}, 1.17f},
    {"aurea.transition.wipe_tiles_grid", R"j([{"param":"wipe_percent","type":"Float","value":50.0}])j",
     {{216,167,1490,4078,7843}, {236,88,5333,1686,1569}, {287,166,0,0,0}, {26,19,0,0,0}, {278,39,4235,8824,7843},
      {165,11,0,0,0}, {43,51,9059,3647,7843}, {159,143,9922,4471,1569}, {188,138,7059,314,1569}, {63,168,588,9922,1569}}, 1.13f},
    {"aurea.transition.wipe_tiles_grid", R"j([{"param":"wipe_percent","type":"Float","value":50.0},{"param":"tile_shapes","type":"Enum","value":1)j"
     R"j(}])j",
     {{207,40,7490,7804,1569}, {165,63,4353,549,1569}, {237,51,8118,3059,1569}, {296,160,7373,1216,1569}, {167,86,6392,4275,7843},
      {163,79,5373,2392,7843}, {84,149,1569,6078,7843}, {18,147,6353,1373,7843}, {176,153,7294,1922,1569}, {255,13,0,0,0}}, 1.17f},
};

} // namespace fx_wipe_test

AUREA_TEST(FxWipeGpu, MatchesTheMeasuredReference) {
    if (!gpu().ok) return;
    using namespace fx_wipe_test;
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

AUREA_TEST(FxWipeGpu, KeepsAlphaAndTheSameLookInTheReducedPreview) {
    if (!gpu().ok) return;
    using namespace fx_wipe_test;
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
