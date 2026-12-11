// Lote Ajuste (FxAdjust.cpp): cada efeito contra a referência medida no After
// Effects, na mesma imagem do lote 1.1.5 (fx115_test::fixture). Dez pontos por caso,
// cor codificada x 10000; padrão e vários controles mexidos. Erro em níveis 0..255.
namespace fx_adjust_test {

using fx115_test::Sample;
struct Case { const char* key; const char* params; Sample points[10]; };

const Case kCases[] = {
    {"aurea.color.weighted_mono", R"j([])j",
     {{300,112,5255,5255,5255}, {218,159,3922,3922,3922}, {184,138,2863,2863,2863}, {265,41,5569,5569,5569}, {19,54,5020,5020,5020},
      {92,155,5569,5569,5569}, {290,2,6275,6275,6275}, {159,146,5098,5098,5098}, {43,142,3137,3137,3137}, {39,84,6863,6863,6863}}},
    {"aurea.color.weighted_mono", R"j([{"param":"weight_red","type":"Float","value":0.8},{"param":"weight_green","type":"Float","value":-0)j"
     R"j(.2},{"param":"weight_blue","type":"Float","value":0.4},{"param":"brightness","type":"Float","value":)j"
     R"j(1.3},{"param":"mix_with_source","type":"Float","value":0.25}])j",
     {{260,55,5020,4824,4118}, {109,51,1961,3608,1569}, {229,46,9216,8314,7255}, {314,80,2627,3490,2196}, {153,90,7843,7137,8549},
      {186,99,10000,10000,10000}, {162,177,9020,8941,9216}, {257,141,4392,4078,6039}, {223,111,5333,4706,4431}, {109,176,6980,5922,5725}}},
    {"aurea.color.gamma_rgb", R"j([])j",
     {{149,39,588,4941,7843}, {269,30,6000,5176,7843}, {272,109,549,3020,1569}, {38,9,5176,941,7843}, {142,8,2667,7608,7843},
      {46,92,7373,9569,1569}, {308,84,2824,5020,1569}, {257,163,3020,6510,1569}, {262,112,392,5686,1569}, {141,92,3804,431,7843}}},
    {"aurea.color.gamma_rgb", R"j([{"param":"gamma","type":"Float","value":1.6},{"param":"gamma_red","type":"Float","value":0.7},{"par)j"
     R"j(am":"from_gamma_blue","type":"Float","value":1.4},{"param":"scale_lights","type":"Float","value":0.9)j"
     R"j(},{"param":"scale_lights_green","type":"Float","value":1.2},{"param":"offset_darks","type":"Float",")j"
     R"j(value":0.1},{"param":"offset_darks_red","type":"Float","value":0.15}])j",
     {{86,89,4667,9373,7490}, {121,45,4196,10000,7490}, {315,4,4471,2980,7490}, {32,35,6941,4353,7490}, {308,123,6549,8902,7490},
      {280,37,5451,10000,2588}, {229,67,7725,6078,7490}, {156,2,3686,7451,7490}, {197,148,6157,7529,2588}, {211,29,7294,9608,7490}}},
    {"aurea.color.tint_lights_darks", R"j([])j",
     {{170,49,3843,39,7843}, {306,156,8235,1216,7843}, {60,91,5804,9686,7843}, {298,151,6902,3255,1569}, {225,114,4588,3725,1569},
      {15,132,7882,2824,1569}, {151,18,824,5725,1569}, {79,97,3098,6980,7843}, {231,91,5686,784,7843}, {195,155,4902,6824,7843}}},
    {"aurea.color.tint_lights_darks", R"j([{"param":"tint_lights","type":"Color","value":[1.0,0.6038273388553378,0.07323895587840543,1.0]},{"p)j"
     R"j(aram":"tint_darks","type":"Color","value":[0.010022825574869039,0.0,0.07323895587840543,1.0]},{"para)j"
     R"j(m":"source_saturation","type":"Float","value":0.5},{"param":"scale_lights","type":"Float","value":1.)j"
     R"j(1},{"param":"offset_darks","type":"Float","value":0.05}])j",
     {{218,65,9059,6039,3529}, {205,107,7608,4000,3529}, {36,12,5647,2314,3529}, {210,70,9725,7020,3529}, {191,58,7373,5059,3529},
      {73,28,8353,4314,3529}, {122,145,8078,7882,3529}, {128,68,3176,4078,3529}, {183,174,7020,7373,3529}, {125,105,4118,1686,3529}}},
    {"aurea.color.invert_luma_chroma", R"j([])j",
     {{140,108,5059,6588,8431}, {142,114,4353,4941,8431}, {174,121,0,2902,8431}, {304,28,7961,7373,8431}, {179,79,2745,4275,2157},
      {115,44,6980,0,2157}, {18,72,2235,4745,8431}, {263,19,2431,7294,8431}, {130,172,1216,9333,2157}, {302,39,8588,7373,2157}}},
    {"aurea.color.invert_luma_chroma", R"j([{"param":"invert_chroma","type":"Bool","value":false},{"param":"invert_green","type":"Bool","value")j"
     R"j(:true},{"param":"scale_lights","type":"Float","value":0.8},{"param":"tint_lights","type":"Color","va)j"
     R"j(lue":[0.7874122893956174,1.0,0.44798841244188325,1.0]},{"param":"tint_darks","type":"Color","value":)j"
     R"j([0.0,0.010022825574869039,0.033104766570885055,1.0]},{"param":"offset_darks","type":"Float","value":)j"
     R"j(0.05},{"param":"saturation","type":"Float","value":1.4}])j",
     {{4,120,5843,6235,1333}, {6,54,4431,5294,5608}, {159,155,7059,7098,4980}, {31,118,5176,4863,2235}, {170,25,4549,3686,6941},
      {269,150,1176,4980,4745}, {154,168,8549,5176,3098}, {193,161,0,5843,3647}, {305,102,627,5333,4314}, {90,27,2784,6784,3804}}},
    {"aurea.color.duotone_soft", R"j([])j",
     {{179,35,1843,1686,3098}, {239,165,1451,1294,2863}, {79,99,5686,5137,5412}, {17,33,2314,2078,3412}, {121,157,5804,5216,5490},
      {308,114,6510,5882,5922}, {186,102,8902,8000,7333}, {21,68,6275,5686,5765}, {312,74,4745,4275,4863}, {69,44,6510,5882,5882}}},
    {"aurea.color.duotone_soft", R"j([{"param":"color1","type":"Color","value":[1.0,0.7874122893956174,0.033104766570885055,1.0]},{"param)j"
     R"j(":"color0","type":"Color","value":[0.033104766570885055,0.0,0.13286832155381798,1.0]},{"param":"inve)j"
     R"j(rt","type":"Bool","value":true},{"param":"threshold","type":"Float","value":0.4},{"param":"softness")j"
     R"j(,"type":"Float","value":0.5},{"param":"mix_with_source","type":"Float","value":0.2}])j",
     {{227,8,3059,1647,4784}, {308,156,5098,2392,4314}, {181,84,3529,1765,3412}, {242,98,5373,4471,2745}, {152,58,7451,6549,2157},
      {143,134,3059,1961,4784}, {19,6,8549,7255,1882}, {229,67,4235,1922,4510}, {255,7,7569,4627,2471}, {288,23,2471,1725,4784}}},
    {"aurea.color.tritone", R"j([])j",
     {{133,172,4392,4392,4392}, {36,117,5255,5255,5255}, {232,77,2980,2980,2980}, {26,94,8980,8980,8980}, {138,155,5294,5294,5294},
      {217,62,6980,6980,6980}, {20,105,7725,7725,7725}, {90,122,549,549,549}, {274,64,7333,7333,7333}, {287,93,1137,1137,1137}}},
    {"aurea.color.tritone", R"j([{"param":"color2","type":"Color","value":[1.0,1.0,0.21404114048223255,1.0]},{"param":"color1","type)j"
     R"j(":"Color","value":[0.6038273388553378,0.033104766570885055,0.07323895587840543,1.0]},{"param":"color)j"
     R"j(0","type":"Color","value":[0.0,0.0,0.07323895587840543,1.0]},{"param":"softness","type":"Float","val)j"
     R"j(ue":0.7},{"param":"softness_12","type":"Float","value":0.5},{"param":"color1_at","type":"Float","val)j"
     R"j(ue":0.4},{"param":"mix_with_source","type":"Float","value":0.1}])j",
     {{169,136,8745,4549,4078}, {251,162,6784,2039,2863}, {317,28,2627,863,2863}, {132,166,8078,2039,3490}, {99,2,8039,2392,2863},
      {184,134,8000,1961,3490}, {236,144,7216,2314,2863}, {205,26,8353,4549,4039}, {269,75,7490,2824,2863}, {269,145,7529,2275,2863}}},
    {"aurea.color.quadtone_soft", R"j([])j",
     {{308,4,3490,3490,3490}, {275,112,1333,1333,1333}, {155,141,6078,6078,6078}, {302,92,4392,4392,4392}, {29,129,5059,5059,5059},
      {74,41,6471,6471,6471}, {62,36,6353,6353,6353}, {289,65,2902,2902,2902}, {35,33,4471,4471,4471}, {126,62,3647,3647,3647}}},
    {"aurea.color.quadtone_soft", R"j([{"param":"color3","type":"Color","value":[1.0,0.8900054069935289,0.6038273388553378,1.0]},{"param":)j"
     R"j("color2","type":"Color","value":[0.7874122893956174,0.21404114048223255,0.010022825574869039,1.0]},{)j"
     R"j("param":"color1","type":"Color","value":[0.07323895587840543,0.010022825574869039,0.2140411404822325)j"
     R"j(5,1.0]},{"param":"softness","type":"Float","value":0.6},{"param":"softness_23","type":"Float","value)j"
     R"j(":1.5},{"param":"color2_at","type":"Float","value":0.6},{"param":"mix_with_source","type":"Float","v)j"
     R"j(alue":0.15}])j",
     {{100,168,6824,4157,2157}, {275,102,2627,1373,5451}, {313,61,2784,1412,5451}, {45,49,9059,4784,2039}, {30,169,8157,5569,1098},
      {71,80,8588,6118,1804}, {65,174,5098,3569,2941}, {51,92,8980,6941,2980}, {302,93,5176,2941,4000}, {286,159,6353,3529,2588}}},
    {"aurea.color.threshold_soft", R"j([])j",
     {{244,132,0,10000,0}, {184,104,10000,10000,10000}, {264,77,0,10000,0}, {300,156,10000,0,10000}, {120,74,0,9216,0},
      {227,164,0,0,10000}, {32,14,4314,0,10000}, {80,77,2745,10000,10000}, {53,93,10000,10000,0}, {173,169,10000,10000,10000}}},
    {"aurea.color.threshold_soft", R"j([{"param":"threshold","type":"Float","value":0.4},{"param":"threshold_add_color","type":"Color","val)j"
     R"j(ue":[0.010022825574869039,0.0,0.033104766570885055,1.0]},{"param":"softness","type":"Float","value":)j"
     R"j(0.5},{"param":"soft_rel_green","type":"Float","value":0.5},{"param":"saturation","type":"Float","val)j"
     R"j(ue":0.6}])j",
     {{237,46,7725,3059,1686}, {250,143,706,706,6549}, {216,121,3765,627,627}, {99,128,0,0,0}, {44,112,7843,9608,9451},
      {293,172,8000,1961,7804}, {96,60,4157,8392,2353}, {197,72,10000,10000,9804}, {233,37,9922,9725,9725}, {55,10,6902,1176,1176}}},
    {"aurea.light.hotspots_threshold", R"j([])j",
     {{150,39,118,980,1647}, {96,163,1255,2588,471}, {259,149,471,627,1686}, {189,21,0,0,0}, {237,108,0,0,0},
      {289,86,196,431,2157}, {56,106,784,1098,1216}, {146,118,0,0,0}, {120,55,588,3216,3059}, {41,171,1059,5922,4784}}},
    {"aurea.light.hotspots_threshold", R"j([{"param":"blur_input","type":"Float","value":3.0},{"param":"threshold","type":"Float","value":0.5},)j"
     R"j({"param":"threshold_add_color","type":"Color","value":[0.0,0.010022825574869039,0.0,1.0]},{"param":")j"
     R"j(saturation","type":"Float","value":1.5},{"param":"brightness","type":"Float","value":1.4}])j",
     {{240,83,1020,196,1059}, {76,112,0,0,0}, {132,113,2235,1294,4941}, {30,34,5176,235,6941}, {234,12,7255,4706,6235},
      {216,74,5686,3373,1451}, {3,136,10000,275,7294}, {223,145,510,6706,0}, {284,130,0,0,0}, {267,21,3529,1647,39}}},
    {"aurea.color.hue_sat_bright", R"j([])j",
     {{292,162,7059,2039,1569}, {221,143,2784,9961,1569}, {236,156,0,2039,7843}, {283,94,667,2314,1569}, {259,163,3255,7137,1569},
      {95,10,8039,5608,1569}, {55,7,7020,1882,1569}, {139,5,3255,8196,1569}, {83,46,6627,6235,7843}, {225,45,10000,7020,1569}}},
    {"aurea.color.hue_sat_bright", R"j([{"param":"hue_shift","type":"Float","value":0.3},{"param":"preserve_luma","type":"Bool","value":tru)j"
     R"j(e},{"param":"saturation","type":"Float","value":1.3},{"param":"brightness","type":"Float","value":0.)j"
     R"j(9},{"param":"scale_colors","type":"Color","value":[1.0,0.7874122893956174,0.6038273388553378,1.0]},{)j"
     R"j("param":"offset_darks","type":"Float","value":0.05}])j",
     {{302,35,6980,1137,2863}, {309,101,7922,3922,7882}, {79,8,6471,6510,1725}, {98,105,7686,0,3765}, {36,31,6353,3804,784},
      {38,121,7255,4275,3294}, {29,5,6549,1647,235}, {146,56,1922,2314,4078}, {182,167,902,6510,6667}, {272,96,8941,0,6471}}},
    {"aurea.color.clamp_chroma", R"j([])j",
     {{205,144,4588,6039,7843}, {140,117,5647,5412,1569}, {70,109,3216,5373,1569}, {76,35,8314,4706,7843}, {242,103,3451,6275,1569},
      {121,8,5529,8157,3137}, {76,143,157,3569,1569}, {149,170,7451,2627,2431}, {286,152,5569,7059,2039}, {7,10,1608,78,1569}}},
    {"aurea.color.clamp_chroma", R"j([{"param":"clamp_chroma","type":"Float","value":0.3},{"param":"scale_chroma","type":"Float","value":)j"
     R"j(1.2},{"param":"clamp_luma","type":"Float","value":0.7},{"param":"scale_luma","type":"Float","value":)j"
     R"j(1.1}])j",
     {{184,61,7137,4784,8745}, {268,57,4863,7098,3137}, {50,21,7137,3373,7333}, {97,112,1569,2471,5529}, {41,142,3961,2118,6078},
      {97,57,5216,9059,8196}, {211,153,5373,8549,4588}, {139,142,7098,8196,7490}, {98,24,7216,7020,8902}, {263,136,1882,392,1843}}},
    {"aurea.color.channel_switcher", R"j([])j",
     {{239,157,431,863,7843}, {159,36,1529,3255,7843}, {186,102,9882,8627,7843}, {123,114,3412,1961,7843}, {85,109,1451,3961,7843},
      {252,18,8941,784,7843}, {145,118,6314,6510,1569}, {18,113,9020,7294,7843}, {290,147,5647,7294,7843}, {218,143,3137,9137,7843}}},
    {"aurea.color.channel_switcher", R"j([{"param":"red_from","type":"Enum","value":1},{"param":"green_from","type":"Enum","value":4},{"param)j"
     R"j(":"blue_from","type":"Enum","value":5},{"param":"scale_red","type":"Float","value":0.8},{"param":"of)j"
     R"j(fset_green","type":"Float","value":0.1},{"param":"mix_with_source","type":"Float","value":0.2}])j",
     {{116,59,5686,6078,8314}, {28,129,3373,5137,9569}, {101,154,6863,8039,9569}, {149,159,3059,5020,9569}, {45,30,2863,3882,8314},
      {111,6,6118,7529,9569}, {157,116,6824,7373,8314}, {211,39,7176,7686,8314}, {53,101,6510,6980,8314}, {202,168,5333,6667,9569}}},
    {"aurea.color.show_bad_colors", R"j([])j",
     {{285,68,1137,5725,1569}, {53,46,9843,3725,7843}, {280,82,627,5373,7843}, {315,117,6235,5804,1569}, {190,19,3843,2471,1569},
      {188,68,7451,6157,7843}, {268,25,6510,4588,1569}, {62,118,3451,4000,1569}, {216,148,2980,9961,7843}, {167,68,4980,1569,1569}}},
    {"aurea.color.show_bad_colors", R"j([{"param":"min_luma","type":"Float","value":0.15},{"param":"max_luma","type":"Float","value":0.8},{")j"
     R"j(param":"max_chroma","type":"Float","value":0.7},{"param":"high_color","type":"Color","value":[1.0,1.)j"
     R"j(0,0.0,1.0]},{"param":"low_color","type":"Color","value":[0.0,1.0,1.0,1.0]}])j",
     {{98,67,10000,10000,0}, {211,96,7647,3725,1569}, {95,39,5765,7020,1569}, {226,45,10000,10000,0}, {68,60,7294,6353,7843},
      {271,82,1686,8431,1569}, {189,16,3490,2118,1569}, {110,134,3451,4980,7843}, {246,103,2980,7451,1569}, {278,54,10000,10000,0}}},
    {"aurea.color.tint_lights_darks", R"j([{"param":"tint_lights","type":"Color","value":[0.033104766570885055,0.7874122893956174,0.0732389558)j"
     R"j(7840543,1.0]},{"param":"tint_darks","type":"Color","value":[0.6038273388553378,0.010022825574869039,)j"
     R"j(0.05087608817155679,1.0]},{"param":"offset_darks","type":"Float","value":0.1},{"param":"scale_lights)j"
     R"j(","type":"Float","value":0.9}])j",
     {{53,15,9020,3176,3490}, {65,136,9020,2431,3490}, {287,25,9020,7490,3490}, {160,25,9020,4275,3490}, {268,25,9020,4824,3490},
      {204,16,9020,5529,3490}, {235,161,9020,2471,3490}, {233,49,9020,4706,3490}, {268,55,9020,6275,3490}, {240,148,9020,4000,3490}}},
    {"aurea.color.invert_luma_chroma", R"j([{"param":"invert_chroma","type":"Bool","value":false},{"param":"tint_darks","type":"Color","value":)j"
     R"j([0.0,0.010022825574869039,0.033104766570885055,1.0]},{"param":"tint_lights","type":"Color","value":[)j"
     R"j(0.7874122893956174,0.003935939504088967,1.0,1.0]}])j",
     {{155,111,4706,1020,1882}, {272,34,2353,1020,6118}, {8,78,3333,1020,5608}, {59,157,3059,1020,5412}, {275,68,0,1020,5412},
      {99,127,7412,1020,8549}, {145,19,2863,1020,4627}, {211,130,6745,1020,5255}, {24,138,9765,1020,6824}, {170,147,8235,1020,8784}}},
};

} // namespace fx_adjust_test

AUREA_TEST(FxAdjustGpu, MatchesTheMeasuredReference) {
    if (!gpu().ok) return;
    using namespace fx_adjust_test;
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

AUREA_TEST(FxAdjustGpu, KeepsAlphaAndTheSameLookInTheReducedPreview) {
    if (!gpu().ok) return;
    using namespace fx_adjust_test;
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
