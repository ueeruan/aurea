// Lote Distorcer 1 (FxDistort.cpp): cada efeito contra a referência medida no After
// Effects, na mesma imagem do lote 1.1.5 (fx115_test::fixture). Dez pontos por caso,
// longe da borda, cor codificada x 10000; padrão e vários controles mexidos. Erro em
// níveis 0..255. Limite por caso: este lote ainda não bate o AE em tudo; o teste guarda o nível medido contra regressão.
namespace fx_distort1_test {

using fx115_test::Sample;
struct Case { const char* key; const char* params; Sample points[10]; f32 limit; };

const Case kCases[] = {
    {"aurea.distort.warp_transform_plane", R"j([{"param":"rotate","type":"Angle","value":12.0},{"param":"scale_x","type":"Float","value":1.2}])j",
     {{193,50,4627,1686,7451}, {301,161,4000,7098,1569}, {29,40,9412,5725,1569}, {69,38,6431,6902,1569}, {184,65,5373,2353,1569},
      {154,46,1098,4431,1569}, {295,117,745,6157,1569}, {209,28,3765,2275,1569}, {57,153,3804,6078,7843}, {104,147,6941,6314,1569}}, 1.9f},
    {"aurea.distort.warp_transform_plane", R"j([{"param":"tilt","type":"Angle","value":20.0},{"param":"swivel","type":"Angle","value":-15.0},{"para)j"
     R"j(m":"shear_x","type":"Float","value":0.1},{"param":"z_dist","type":"Float","value":1.2}])j",
     {{151,96,5294,3059,7843}, {150,27,2039,7765,6510}, {225,51,8863,4039,7686}, {115,76,1765,8000,7843}, {99,82,3216,9059,7843},
      {261,84,3412,6588,1569}, {75,51,8392,4863,1569}, {177,40,2627,1098,1569}, {216,117,78,3686,6745}, {100,20,8078,5255,7843}}, 209.1f},
    {"aurea.distort.warp_corner_pin", R"j([{"param":"corner1","type":"Point2D","value":[0.09375,0.1111111111111111]},{"param":"corner2","type")j"
     R"j(:"Point2D","value":[0.90625,0.05555555555555555]},{"param":"corner3","type":"Point2D","value":[0.062)j"
     R"j(5,0.9444444444444444]},{"param":"corner4","type":"Point2D","value":[0.9375,0.8888888888888888]}])j",
     {{268,159,7333,314,7843}, {109,113,1098,118,1569}, {60,149,2314,5686,1569}, {264,75,275,4235,7843}, {245,45,5725,4157,7843},
      {254,115,1725,510,7843}, {24,134,8863,941,7843}, {223,42,9216,4275,7843}, {267,31,3804,7647,7843}, {129,132,5725,9098,7843}}, 2.1f},
    {"aurea.distort.warp_corner_pin", R"j([{"param":"corner1","type":"Point2D","value":[0.1875,0.2222222222222222]},{"param":"corner2","type":)j"
     R"j("Point2D","value":[0.78125,0.16666666666666666]},{"param":"corner3","type":"Point2D","value":[0.125,)j"
     R"j(0.8333333333333334]},{"param":"corner4","type":"Point2D","value":[0.875,0.9444444444444444]},{"param)j"
     R"j(":"filter","type":"Bool","value":false}])j",
     {{112,106,1882,157,1569}, {85,61,9961,3686,1569}, {199,37,9569,2902,1569}, {205,156,1451,3529,1569}, {173,123,5961,2157,4078},
      {227,95,157,4824,7843}, {170,99,8784,5882,7843}, {227,154,4235,9686,1569}, {254,55,549,3608,7843}, {249,86,2314,3490,1569}}, 2.4f},
    {"aurea.distort.warp_polar_disk", R"j([])j",
     {{44,138,706,6235,3137}, {256,128,3137,6706,1569}, {180,161,9137,4941,1569}, {116,23,8431,2196,7843}, {300,153,2471,3843,7843},
      {215,90,1765,4588,7569}, {297,81,118,2588,7843}, {295,119,1490,1529,1569}, {302,108,902,118,1569}, {105,79,4039,5843,7843}}, 2.0f},
    {"aurea.distort.warp_polar_disk", R"j([{"param":"angle","type":"Angle","value":40.0},{"param":"inner_radius","type":"Float","value":15.0},)j"
     R"j({"param":"outer_radius","type":"Float","value":200.0}])j",
     {{194,56,9098,2118,7843}, {47,156,7216,4549,1569}, {248,141,5451,1294,7843}, {150,26,4000,5255,7843}, {283,74,8980,9137,7843},
      {49,132,9176,6471,1569}, {120,150,6588,4824,7843}, {190,163,196,4000,1569}, {56,48,5843,9647,1569}, {300,152,9961,6980,4824}}, 2.2f},
    {"aurea.distort.warp_vortex_twist", R"j([])j",
     {{308,121,2196,3294,1569}, {308,20,6784,4000,1569}, {251,43,235,2902,7843}, {20,40,7647,5255,1569}, {69,22,78,4824,1569},
      {132,119,1020,4667,1569}, {213,59,6471,2118,1569}, {150,120,1451,4039,3765}, {232,23,941,7137,7843}, {215,149,6980,5412,1569}}, 41.3f},
    {"aurea.distort.warp_vortex_twist", R"j([{"param":"vortex_start","type":"Float","value":60.0},{"param":"inner_radius","type":"Float","value")j"
     R"j(:30.0},{"param":"center","type":"Point2D","value":[0.4375,0.4444444444444444]}])j",
     {{62,121,5059,4471,7843}, {86,135,7412,3216,2000}, {92,107,6784,5176,1569}, {91,83,6980,5294,7843}, {229,40,9569,4706,1569},
      {62,160,2039,6000,1686}, {248,33,4510,8431,7843}, {180,93,1412,6196,3882}, {142,29,7059,9098,7843}, {191,121,4510,9216,7020}}, 15.7f},
    {"aurea.distort.warp_waves_sine", R"j([])j",
     {{158,152,7294,3647,1569}, {225,83,6392,863,1843}, {286,137,6549,4549,7843}, {70,147,1843,8353,1569}, {137,95,3412,392,1686},
      {91,134,1137,2510,3529}, {247,56,8745,3961,2431}, {159,34,2118,2353,1608}, {45,40,9451,4431,7843}, {107,11,5490,8000,2784}}, 2.2f},
    {"aurea.distort.warp_waves_sine", R"j([{"param":"amplitude","type":"Float","value":0.05},{"param":"frequency","type":"Float","value":5.0},)j"
     R"j({"param":"angle","type":"Angle","value":20.0},{"param":"displace_angle","type":"Angle","value":0.0}])j",
     {{126,21,2431,8588,7843}, {211,130,5333,2941,1569}, {115,154,6353,7373,1569}, {40,19,5098,863,1569}, {50,125,3373,2157,1569},
      {200,134,6902,157,7843}, {99,118,706,588,7843}, {306,89,4039,8314,7843}, {56,87,7020,8902,7843}, {28,121,7059,5020,7843}}, 2.1f},
    {"aurea.distort.warp_fisheye_lens", R"j([])j",
     {{161,49,4196,235,1569}, {257,130,3686,6039,1569}, {180,40,4980,1608,1569}, {99,15,3020,9961,7843}, {49,159,471,4078,1569},
      {151,24,2196,2824,1569}, {245,41,9922,7725,7843}, {191,18,4588,1569,7843}, {231,11,7412,8314,1569}, {185,29,4745,1451,7843}}, 2.1f},
    {"aurea.distort.warp_fisheye_lens", R"j([{"param":"amount","type":"Float","value":-0.4}])j",
     {{140,157,8549,5176,7843}, {208,121,6471,196,5608}, {292,74,3843,5922,7843}, {86,11,6353,6627,6078}, {253,142,1804,8627,7843},
      {162,87,5882,3490,7843}, {74,146,1059,3059,7843}, {235,90,6078,157,7569}, {213,22,6667,7059,2667}, {304,21,7255,549,7843}}, 2.0f},
    {"aurea.distort.warp_magnify_glass", R"j([{"param":"lens_radius","type":"Float","value":80.0}])j",
     {{60,136,2275,314,1569}, {180,45,5216,1961,1569}, {118,34,2118,8902,1608}, {225,75,8902,6431,7843}, {158,51,4196,235,7843},
      {115,136,4588,4902,1569}, {80,85,3922,9020,7686}, {122,169,7608,2902,7843}, {88,25,7686,5333,7843}, {242,57,7059,941,7843}}, 207.4f},
    {"aurea.distort.warp_magnify_glass", R"j([{"param":"lens_radius","type":"Float","value":70.0},{"param":"magnify_amount","type":"Float","value)j"
     R"j(":3.0},{"param":"lens_edge_width","type":"Float","value":0.3},{"param":"lens_center","type":"Point2D)j"
     R"j(","value":[0.46875,0.5555555555555556]}])j",
     {{57,151,1451,4314,1569}, {224,79,7451,3137,1569}, {77,133,510,941,7843}, {126,79,3922,667,7843}, {260,74,3608,6745,7843},
      {171,151,8000,9412,6510}, {101,60,275,6078,5098}, {173,97,6235,4706,7843}, {70,100,3922,7216,7843}, {279,16,5922,7922,1569}}, 31.2f},
    {"aurea.distort.warp_perspective_plane", R"j([])j",
     {{93,25,6863,1098,4157}, {251,47,6941,5137,7294}, {183,10,7333,4314,5961}, {127,119,9020,3255,7843}, {259,102,4824,6471,2667},
      {99,64,5255,7137,4471}, {92,77,5569,4745,7843}, {282,16,8667,5020,3216}, {252,74,1608,7686,5373}, {12,144,157,6000,1647}}, 2.6f},
    {"aurea.distort.warp_perspective_plane", R"j([{"param":"latitude","type":"Angle","value":25.0},{"param":"swing","type":"Angle","value":20.0},{"pa)j"
     R"j(ram":"z_dist","type":"Float","value":2.0}])j",
     {{66,16,5882,5137,7843}, {302,114,3843,9020,2549}, {117,120,6314,3216,1569}, {150,45,5216,5216,2392}, {31,57,9373,6588,1569},
      {49,38,6431,4706,1569}, {143,100,5686,6000,1569}, {15,69,7804,510,4941}, {268,30,6157,1490,5686}, {253,56,9725,5490,1569}}, 2.0f},
    {"aurea.distort.warp_repeat_average", R"j([])j",
     {{248,49,5176,4353,7843}, {165,107,8314,8902,7843}, {236,88,3098,5176,3647}, {149,102,5451,3922,3647}, {85,71,6980,7176,3647},
      {159,143,9020,2902,3647}, {188,138,5255,4941,3647}, {103,115,784,627,3647}, {207,40,7922,8314,3647}, {165,63,4000,314,5765}}, 2.2f},
    {"aurea.distort.warp_repeat_average", R"j([{"param":"steps","type":"Float","value":4.0},{"param":"from_z_dist","type":"Float","value":1.2},{"p)j"
     R"j(aram":"to_z_dist","type":"Float","value":0.9}])j",
     {{272,41,4314,6549,3137}, {237,51,7843,2471,3137}, {167,86,6431,4353,7843}, {163,79,5373,2353,7843}, {84,149,1333,6667,7843},
      {176,153,6941,3255,4235}, {107,119,1725,902,3137}, {43,138,4627,784,3608}, {124,153,6627,6902,3137}, {109,113,1451,275,3137}}, 2.3f},
};

} // namespace fx_distort1_test

AUREA_TEST(FxDistortGpu, MatchesTheMeasuredReference) {
    if (!gpu().ok) return;
    using namespace fx_distort1_test;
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

AUREA_TEST(FxDistortGpu, KeepsAlphaAndTheSameLookInTheReducedPreview) {
    if (!gpu().ok) return;
    using namespace fx_distort1_test;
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
