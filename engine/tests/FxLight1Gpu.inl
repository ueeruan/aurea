// Lote Iluminação 1 e 2 (Glow, GlowNoise, GlowDarks, GlowRings): cada efeito contra a referência medida no After
// Effects, na mesma imagem do lote 1.1.5 (fx115_test::fixture). Dez pontos por caso,
// longe da borda, cor codificada x 10000; padrão e vários controles mexidos. Erro em
// níveis 0..255. Limite por caso: este lote ainda não bate o AE em tudo; o teste guarda o nível medido contra regressão.
namespace fx_light1_test {

using fx115_test::Sample;
struct Case { const char* key; const char* params; Sample points[10]; f32 limit; };

const Case kCases[] = {
    {"aurea.light.glow_threshold", R"j([])j",
     {{193,50,8745,7843,5843}, {301,161,9333,5529,8941}, {29,40,8784,5451,8941}, {69,38,9686,7490,8980}, {184,65,8784,7686,8941},
      {154,46,4667,6980,5765}, {295,117,6196,8275,8902}, {209,28,8980,8863,8980}, {57,153,4235,7765,5882}, {104,147,6471,8941,5843}}, 2.19f},
    {"aurea.light.glow_threshold", R"j([{"param":"glow_width","type":"Float","value":30.0},{"param":"threshold","type":"Float","value":0.3})j"
     R"j(])j",
     {{245,10,10000,7412,8039}, {151,96,8314,6549,9216}, {150,27,1529,8431,6784}, {225,51,10000,9961,8157}, {115,76,2000,9176,6941},
      {99,82,4235,9843,9294}, {261,84,5216,9804,7098}, {232,158,1529,6235,9137}, {75,51,10000,9804,7922}, {177,40,6235,3137,6353}}, 2.38f},
    {"aurea.light.glow_threshold", R"j([{"param":"combine","type":"Enum","value":1},{"param":"brightness","type":"Float","value":1.0},{"par)j"
     R"j(am":"color","type":"Color","value":[1.0,0.31854677812509186,0.07323895587840543,1.0]}])j",
     {{216,117,8157,3608,8627}, {213,161,4392,8353,2314}, {137,157,10000,5961,2353}, {302,150,10000,3569,8588}, {100,20,9725,8353,2353},
      {268,159,6039,10000,8588}, {109,113,3529,1765,2314}, {60,149,2941,5647,2314}, {264,75,5098,9686,2314}, {245,45,10000,2902,8627}}, 1.98f},
    {"aurea.light.glow_threshold", R"j([{"param":"combine","type":"Enum","value":4},{"param":"width_red","type":"Float","value":2.0},{"para)j"
     R"j(m":"width_blue","type":"Float","value":0.5},{"param":"glow_width","type":"Float","value":50.0}])j",
     {{300,136,5961,6745,1569}, {254,115,745,7412,8157}, {24,134,7490,2039,7725}, {223,42,9765,8784,8824}, {267,31,6824,4549,7804},
      {129,132,6078,7529,1569}, {242,13,9765,4863,1961}, {85,161,1843,9843,1569}, {179,31,3176,314,1098}, {112,106,1137,863,1137}}, 2.14f},
    {"aurea.light.glow_threshold", R"j([{"param":"show","type":"Enum","value":1},{"param":"threshold","type":"Float","value":0.4}])j",
     {{10,77,5137,4157,5569}, {85,61,3059,4745,902}, {199,37,4118,3647,5137}, {284,134,1529,2784,588}, {205,156,2275,6000,980},
      {35,126,3333,2039,4353}, {276,106,0,0,0}, {173,123,8039,5490,1255}, {227,95,3922,235,5294}, {170,99,5490,5176,1098}}, 2.2f},
    {"aurea.light.glow_darks_spread", R"j([])j",
     {{227,154,863,3922,5137}, {254,55,4196,1804,5176}, {272,45,3216,5373,1020}, {206,161,2314,6471,1020}, {301,160,5647,431,5137},
      {249,86,2863,3843,5137}, {44,138,3059,118,5176}, {256,128,78,2824,1020}, {180,161,4588,3961,5137}, {116,23,3490,6549,1020}}, 2.16f},
    {"aurea.light.glow_darks_spread", R"j([{"param":"glow_width","type":"Float","value":40.0},{"param":"darkness","type":"Float","value":1.0},)j"
     R"j({"param":"threshold","type":"Float","value":0.4}])j",
     {{300,153,7176,980,3020}, {215,90,7569,1882,588}, {297,81,0,196,3059}, {295,119,2510,4863,3059}, {302,108,2431,5216,588},
      {105,79,0,6314,588}, {194,56,7098,4667,588}, {47,156,314,3216,588}, {248,141,0,1451,3059}, {150,26,0,4157,588}}, 2.09f},
    {"aurea.light.glow_noise_spread", R"j([{"param":"noise_amplitude","type":"Float","value":0.0},{"param":"glow_width","type":"Float","value")j"
     R"j(:30.0}])j",
     {{283,74,2118,7765,5569}, {49,132,5059,2941,4902}, {120,150,8510,9765,6196}, {190,163,7255,9294,8902}, {56,48,10000,7176,9137},
      {300,152,9412,5922,9059}, {308,121,8078,9020,8902}, {308,20,3294,3373,5216}, {251,43,9216,3412,6078}, {20,40,7216,3020,8745}}, 2.18f},
    {"aurea.light.glow_rings_color", R"j([{"param":"glow_width","type":"Float","value":50.0}])j",
     {{69,22,9843,4000,2627}, {132,119,4863,4980,7843}, {213,59,9686,8824,7843}, {150,120,7059,7882,7843}, {232,23,9098,6510,2510},
      {215,149,3020,9922,7843}, {62,121,3216,4784,7843}, {86,135,2353,5961,7843}, {92,107,2314,4510,7843}, {91,83,2784,8196,7843}}, 1.84f},
    {"aurea.light.glow_rings_color", R"j([{"param":"glow_width","type":"Float","value":30.0},{"param":"thickness_red","type":"Float","value":)j"
     R"j(1.0},{"param":"thickness_green","type":"Float","value":0.2},{"param":"combine","type":"Enum","value")j"
     R"j(:1}])j",
     {{229,40,9922,6314,7843}, {62,160,2549,7451,7843}, {248,33,8235,2863,7059}, {180,93,8471,8314,7843}, {142,29,1333,6824,1882},
      {191,121,8039,4000,7843}, {158,152,9490,3608,7843}, {225,83,7020,3451,7922}, {286,137,4392,8510,7843}, {70,147,2314,4471,5765}}, 1.92f},
};

} // namespace fx_light1_test

AUREA_TEST(FxLight1Gpu, MatchesTheMeasuredReference) {
    if (!gpu().ok) return;
    using namespace fx_light1_test;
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

AUREA_TEST(FxLight1Gpu, KeepsAlphaAndTheSameLookInTheReducedPreview) {
    if (!gpu().ok) return;
    using namespace fx_light1_test;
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
