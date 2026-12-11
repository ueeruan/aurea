// Lote Desfoque 1 (FxBlur.cpp): cada efeito contra a referência medida no After
// Effects, na mesma imagem do lote 1.1.5 (fx115_test::fixture). Dez pontos por caso,
// longe da borda, cor codificada x 10000; padrão e vários controles mexidos. Erro em
// níveis 0..255.
namespace fx_blur_test {

using fx115_test::Sample;
struct Case { const char* key; const char* params; Sample points[10]; };

const Case kCases[] = {
    {"aurea.blur.filter_box_gauss", R"j([])j",
     {{50,30,6549,3804,4667}, {249,89,4431,4980,4706}, {187,106,6353,5020,4706}, {223,14,6471,5020,4706}, {155,33,3569,5098,4706},
      {130,158,5961,4980,4706}, {174,21,3961,4784,4706}, {172,30,4078,4784,4706}, {236,161,3373,5020,4706}, {303,109,3686,5020,4706}}},
    {"aurea.blur.filter_box_gauss", R"j([{"param":"blur_amount","type":"Float","value":6.0},{"param":"blur_rel_x","type":"Float","value":1.5)j"
     R"j(},{"param":"blur_rel_y","type":"Float","value":0.5},{"param":"brightness","type":"Float","value":1.2)j"
     R"j(},{"param":"offset_darks","type":"Float","value":0.04},{"param":"mix_with_source","type":"Float","va)j"
     R"j(lue":0.2},{"param":"filter","type":"Enum","value":1}])j",
     {{270,69,3490,10000,9176}, {53,91,7804,10000,3451}, {143,116,7020,6745,3333}, {308,54,902,1882,2118}, {266,32,7333,5216,8471},
      {114,136,4902,7176,3608}, {84,117,1373,2863,8039}, {147,91,5333,1843,7922}, {292,140,6353,9725,9020}, {261,97,2196,10000,7059}}},
    {"aurea.blur.channel_amounts", R"j([])j",
     {{304,166,8784,4980,4667}, {50,42,9176,4471,4706}, {102,98,314,5294,4706}, {257,87,2941,4980,4706}, {305,66,1059,4745,4706},
      {288,104,2039,4980,4706}, {226,47,9725,4980,4706}, {187,138,7176,4980,4706}, {276,148,4078,4980,4706}, {300,30,2353,4588,4706}}},
    {"aurea.blur.channel_amounts", R"j([{"param":"blur_amount","type":"Float","value":60.0},{"param":"blur_red","type":"Float","value":1.2})j"
     R"j(,{"param":"blur_green","type":"Float","value":0.3},{"param":"blur_blue","type":"Float","value":0.7},)j"
     R"j({"param":"scale_green","type":"Float","value":1.1},{"param":"offset_darks","type":"Float","value":0.)j"
     R"j(03},{"param":"mix_with_source","type":"Float","value":0.1}])j",
     {{243,84,5059,4118,5176}, {215,54,6510,8471,5176}, {14,23,5647,1059,5020}, {301,153,5569,4000,5059}, {101,78,4118,8314,4549},
      {82,33,6118,5882,4549}, {267,117,3647,4196,4549}, {32,42,6510,2863,5137}, {179,154,6118,4118,4549}, {308,44,3216,2745,5176}}},
    {"aurea.blur.chroma_split", R"j([])j",
     {{193,15,3137,2941,2902}, {62,42,7608,6000,5804}, {142,65,3020,4235,3882}, {228,85,3333,2745,2431}, {111,154,7569,7882,7490},
      {197,121,5373,4471,4157}, {233,64,5922,4980,4627}, {277,12,7373,6863,6941}, {102,35,6392,7490,6078}, {11,169,7020,7451,6863}}},
    {"aurea.blur.chroma_split", R"j([{"param":"blur_chroma","type":"Float","value":9.0},{"param":"blur_luminance","type":"Float","value")j"
     R"j(:1.5},{"param":"scale_chroma","type":"Float","value":1.3},{"param":"scale_luminance","type":"Float",)j"
     R"j("value":0.9},{"param":"mix_with_source","type":"Float","value":0.15}])j",
     {{36,83,8980,6863,627}, {255,120,0,6078,3647}, {266,18,7412,2863,1490}, {159,15,0,4235,4235}, {67,145,39,3294,1804},
      {31,104,7725,8471,4157}, {16,59,6667,2980,5137}, {289,60,196,5216,3647}, {102,24,5373,6392,1569}, {242,37,9020,1647,1922}}},
    {"aurea.blur.line_direction", R"j([])j",
     {{159,13,1176,4314,2902}, {16,144,6275,4392,5804}, {12,84,8588,6667,5765}, {138,30,1412,6863,2980}, {203,128,6078,1882,3725},
      {305,41,1569,3765,5529}, {286,19,4588,4980,6510}, {52,105,5647,6863,5294}, {270,153,3686,7882,5804}, {231,14,8196,5647,2863}}},
    {"aurea.blur.line_direction", R"j([{"param":"blur_amount","type":"Float","value":30.0},{"param":"angle","type":"Angle","value":25.0},{)j"
     R"j("param":"bias","type":"Float","value":0.7},{"param":"blur_red","type":"Float","value":1.3},{"param":)j"
     R"j("shift_blue","type":"Float","value":0.2},{"param":"filter","type":"Enum","value":2},{"param":"bright)j"
     R"j(ness","type":"Float","value":1.1}])j",
     {{135,138,7216,9725,6784}, {168,40,3020,1608,2784}, {214,24,7608,9098,8431}, {219,12,7216,9686,3020}, {118,56,2039,9373,2824},
      {291,126,4392,7608,1961}, {206,88,9765,7333,6078}, {96,146,2863,7020,8118}, {293,44,2431,6353,2980}, {83,60,6235,8431,2902}}},
    {"aurea.blur.soft_focus_glow", R"j([])j",
     {{153,51,2314,3490,2706}, {131,166,7961,3294,6078}, {120,160,6510,5608,2706}, {160,64,3922,1020,2706}, {290,79,784,3373,6078},
      {242,60,6706,1608,2706}, {309,129,6078,5216,6078}, {273,16,6431,5451,2706}, {42,20,6510,1686,6078}, {169,74,5647,3412,2706}}},
    {"aurea.blur.soft_focus_glow", R"j([{"param":"soft_width","type":"Float","value":10.0},{"param":"mix_with_blurred","type":"Float","valu)j"
     R"j(e":0.3},{"param":"mix_with_source","type":"Float","value":0.1},{"param":"brightness","type":"Float",)j"
     R"j("value":1.15},{"param":"offset_darks","type":"Float","value":0.03}])j",
     {{303,49,902,2039,3059}, {60,145,2039,3451,3686}, {100,128,2314,2745,7098}, {96,97,1529,6039,2863}, {34,115,8118,7412,2745},
      {284,120,3451,4275,3686}, {273,134,3255,3961,7098}, {180,158,7529,5137,7098}, {153,33,980,5451,8157}, {176,110,10000,10000,8078}}},
    {"aurea.blur.median_window", R"j([])j",
     {{62,32,9804,3333,7843}, {209,80,9137,6980,7843}, {154,135,8706,7647,1569}, {215,153,2706,8745,1569}, {60,131,2667,980,7843},
      {172,15,1412,1686,7843}, {31,67,8902,4980,7843}, {201,36,6471,6000,1569}, {173,169,6392,6314,7843}, {52,33,8706,2667,1569}}},
    {"aurea.blur.median_window", R"j([{"param":"size","type":"Float","value":3.0},{"param":"effect","type":"Enum","value":1},{"param":"re)j"
     R"j(d_rel_size_x","type":"Float","value":0.5},{"param":"green_rel_size_y","type":"Float","value":2.0}])j",
     {{299,49,980,2902,7843}, {272,67,2745,9686,7843}, {236,19,9255,5529,1569}, {199,149,4902,6000,1569}, {111,111,1765,392,1569},
      {74,35,8549,4510,7843}, {10,89,8157,7804,7843}, {166,22,1255,2667,7843}, {78,107,2431,5059,1569}, {119,47,2314,9176,1569}}},
};

} // namespace fx_blur_test

AUREA_TEST(FxBlurGpu, MatchesTheMeasuredReference) {
    if (!gpu().ok) return;
    using namespace fx_blur_test;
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
        AUREA_CHECK_MSG(worst < 2.0f, c.key);
    }
    std::printf("\n      ");
}

AUREA_TEST(FxBlurGpu, KeepsAlphaAndTheSameLookInTheReducedPreview) {
    if (!gpu().ok) return;
    using namespace fx_blur_test;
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
