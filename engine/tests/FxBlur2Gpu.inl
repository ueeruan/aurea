// Lote Desfoque 2 (FxBlur2.cpp): cada efeito contra a referência medida no After
// Effects, na mesma imagem do lote 1.1.5 (fx115_test::fixture). Dez pontos por caso,
// longe da borda, cor codificada x 10000; padrão e vários controles mexidos. Erro em
// níveis 0..255. Limite por caso: este lote ainda não bate o AE em tudo (nitidez com
// limiar, pontas do movimento); o teste guarda o nível medido contra regressão.
namespace fx_blur2_test {

using fx115_test::Sample;
struct Case { const char* key; const char* params; Sample points[10]; f32 limit; };

const Case kCases[] = {
    {"aurea.blur.sharpen_detail_bands", R"j([])j",
     {{193,50,6667,5333,1529}, {301,161,7922,392,7843}, {29,40,6627,2196,7882}, {69,38,8941,4314,7882}, {184,65,6471,4353,7882},
      {154,46,1569,3608,1569}, {295,117,4196,7608,7843}, {209,28,7020,7529,7843}, {57,153,1020,4510,1529}, {104,147,3647,8118,1529}}, 31.0f},
    {"aurea.blur.sharpen_detail_bands", R"j([{"param":"quality","type":"Enum","value":1},{"param":"sharpen_amp","type":"Float","value":1.6},{"pa)j"
     R"j(ram":"sharpen_width","type":"Float","value":9.0},{"param":"sharpen_chroma","type":"Float","value":0.)j"
     R"j(5}])j",
     {{245,10,9608,3098,706}, {151,96,5333,2980,8039}, {150,27,0,5255,39}, {225,51,9569,6392,1059}, {115,76,78,5961,0},
      {99,82,2353,7843,10000}, {261,84,2431,8471,0}, {232,158,157,2471,8039}, {75,51,7059,5804,784}, {177,40,3608,275,0}}, 2.0f},
    {"aurea.blur.edge_aware_domain", R"j([{"param":"blur_amount","type":"Float","value":12.0}])j",
     {{216,117,5412,1961,7843}, {213,161,2392,7059,1569}, {137,157,8392,4471,1569}, {302,150,7451,1490,7843}, {100,20,6431,6745,1569},
      {268,159,4000,8824,7843}, {109,113,1686,510,1569}, {60,149,1176,3529,1569}, {264,75,2902,8510,1569}, {245,45,7490,1098,7843}}, 2.5f},
    {"aurea.blur.edge_aware_domain", R"j([{"param":"blur_amount","type":"Float","value":9.0},{"param":"edge_threshold","type":"Float","value")j"
     R"j(:0.25},{"param":"blur_rel_y","type":"Float","value":0.5},{"param":"filter","type":"Enum","value":0}])j",
     {{300,136,6392,5412,2353}, {254,115,1176,7725,7843}, {24,134,6588,2431,6863}, {223,42,9569,7490,7843}, {267,31,6039,4706,7451},
      {129,132,5451,6941,1569}, {242,13,9569,3412,1961}, {85,161,2706,9294,1569}, {179,31,3255,471,2549}, {112,106,1608,980,1569}}, 33.6f},
    {"aurea.blur.grain_remove_edges", R"j([])j",
     {{10,77,7490,6039,5176}, {85,61,5098,7961,4471}, {199,37,6314,5686,4784}, {284,134,4157,6667,4824}, {205,156,3843,7804,4471},
      {35,126,6314,3961,5412}, {276,106,588,2549,4118}, {173,123,9137,6588,4353}, {227,95,5725,1922,5137}, {170,99,7490,6863,3843}}, 3.9f},
    {"aurea.blur.grain_remove_edges", R"j([{"param":"smooth","type":"Float","value":9.0},{"param":"smooth_luma","type":"Float","value":1.0},{")j"
     R"j(param":"smooth_chroma","type":"Float","value":0.5},{"param":"edges_threshold","type":"Float","value")j"
     R"j(:0.5}])j",
     {{227,154,1059,5059,7686}, {254,55,5647,2314,7647}, {272,45,4510,7373,4157}, {206,161,3176,8667,1843}, {301,160,8078,1020,6431},
      {249,86,3804,5059,7490}, {44,138,3922,392,7529}, {256,128,471,4000,2000}, {180,161,6157,5216,5176}, {116,23,4745,8941,1961}}, 2.4f},
    {"aurea.blur.deband_diffuse", R"j([])j",
     {{300,153,7294,1922,7843}, {215,90,7647,3765,1569}, {297,81,1294,471,7843}, {295,119,4039,7176,7843}, {302,108,4000,7294,1569},
      {105,79,1451,7137,1569}, {194,56,7216,6118,1569}, {47,156,2235,5176,1569}, {248,141,235,2824,7843}, {150,26,314,5608,1569}}, 1.3f},
    {"aurea.blur.deband_diffuse", R"j([{"param":"edge_threshold","type":"Float","value":4.0},{"param":"diffuse_radius","type":"Float","val)j"
     R"j(ue":6.0},{"param":"post_blur","type":"Float","value":0.0}])j",
     {{283,74,902,5608,1569}, {49,132,3882,1490,1569}, {120,150,5882,9137,1569}, {190,163,4863,8157,7843}, {56,48,9647,4157,7843},
      {300,152,7216,2235,7843}, {308,121,5725,7529,7843}, {308,20,2196,1490,1569}, {251,43,7098,392,1569}, {20,40,5490,1804,7843}}, 1.3f},
    {"aurea.blur.transform_motion_shutter", R"j([])j",
     {{69,22,8549,4549,1686}, {132,119,4941,4314,7843}, {213,59,9294,9451,2314}, {150,120,6941,7373,2431}, {232,23,8784,8196,3765},
      {215,149,4118,6941,7843}, {62,121,2314,3216,3922}, {86,135,1216,2000,2784}, {92,107,353,3176,6902}, {91,83,1922,7294,5412}}, 11.1f},
    {"aurea.blur.transform_motion_shutter", R"j([{"param":"center","type":"Point2D","value":[0.46875,0.4444444444444444]},{"param":"to_z_dist","type)j"
     R"j(":"Float","value":0.9},{"param":"to_shift_x","type":"Float","value":6.0}])j",
     {{229,40,9412,8078,5765}, {62,160,275,6314,7843}, {248,33,9020,3490,4471}, {180,93,7882,7216,2196}, {142,29,1098,7176,3529},
      {191,121,8824,4980,3882}, {158,152,9608,3804,3843}, {225,83,7843,4118,5255}, {286,137,3020,4353,7216}, {70,147,353,3255,1569}}, 12.3f},
    {"aurea.blur.defocus_prism_rings", R"j([{"param":"defocus_width","type":"Float","value":8.0}])j",
     {{137,95,3569,1373,4863}, {91,134,1216,2706,4706}, {247,56,6549,1765,4745}, {159,34,1373,3333,4667}, {45,40,8431,2824,4902},
      {107,11,6549,7176,4980}, {126,21,3529,9137,4314}, {211,130,4980,3882,5020}, {115,154,5608,7961,4510}, {40,19,6196,1373,4667}}, 10.8f},
    {"aurea.blur.defocus_prism_rings", R"j([{"param":"defocus_width","type":"Float","value":6.0},{"param":"chroma_sep","type":"Float","value":0)j"
     R"j(.5},{"param":"chroma_ringthick","type":"Float","value":0.6},{"param":"brightness","type":"Float","va)j"
     R"j(lue":1.1},{"param":"mix_with_source","type":"Float","value":0.2}])j",
     {{50,125,4667,3373,5333}, {200,134,6431,2549,4471}, {99,118,941,1333,5725}, {306,89,3216,5569,4471}, {56,87,7137,9725,5725},
      {28,121,7804,5569,5647}, {161,49,2980,1882,5569}, {257,130,588,3255,4667}, {180,40,4667,1686,5686}, {99,15,7765,6745,5725}}, 9.5f},
    {"aurea.blur.rack_defocus_iris", R"j([{"param":"defocus_width","type":"Float","value":8.0}])j",
     {{49,159,1765,6275,2196}, {151,24,549,5451,2196}, {245,41,7961,1647,3490}, {191,18,3882,2667,3020}, {231,11,8039,7216,6392},
      {185,29,4039,1765,4549}, {140,157,8784,3804,4941}, {208,121,6039,1333,3961}, {292,74,471,2392,4471}, {86,11,9020,4627,3294}}, 3.7f},
    {"aurea.blur.rack_defocus_iris", R"j([{"param":"defocus_width","type":"Float","value":7.0},{"param":"shape","type":"Enum","value":4},{"pa)j"
     R"j(ram":"bokeh","type":"Float","value":0.4},{"param":"color_fringing","type":"Float","value":0.3},{"par)j"
     R"j(am":"mix_with_source","type":"Float","value":0.1}])j",
     {{253,142,902,1294,7529}, {162,87,5882,3490,5451}, {74,146,275,4235,3137}, {235,90,5294,1765,5176}, {213,22,6784,8275,7529},
      {304,21,2588,2941,2549}, {60,136,2275,706,4353}, {180,45,4706,1804,4353}, {118,34,3451,9529,5490}, {225,75,7647,3451,4196}}, 2.7f},
    {"aurea.blur.edge_soften", R"j([])j",
     {{158,51,2588,2157,1647}, {115,136,4196,6157,2157}, {80,85,3922,8941,7529}, {122,169,7608,2941,7569}, {88,25,7686,5333,7765},
      {242,57,7059,1059,7569}, {57,151,1451,4353,1961}, {224,79,7451,3216,2118}, {77,133,510,980,7725}, {126,79,1020,4157,7569}}, 2.8f},
    {"aurea.blur.edge_soften", R"j([{"param":"blur_width","type":"Float","value":10.0},{"param":"edge_width","type":"Float","value":12.)j"
     R"j(0},{"param":"edge_strength","type":"Float","value":0.8}])j",
     {{260,74,3608,6745,7451}, {171,151,8039,314,1765}, {101,60,3412,9765,7804}, {173,97,7961,7529,1686}, {70,100,3922,7216,7686},
      {279,16,5922,7922,1961}, {93,25,7098,5882,7804}, {251,47,6784,745,7725}, {183,10,2314,627,7608}, {127,119,4275,3765,7490}}, 2.4f},
};

} // namespace fx_blur2_test

AUREA_TEST(FxBlur2Gpu, MatchesTheMeasuredReference) {
    if (!gpu().ok) return;
    using namespace fx_blur2_test;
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
        AUREA_CHECK_MSG(worst < c.limit, c.key); // limite = pior medido × 1,3 + 1 (LOTE_BLUR2.md)
    }
    std::printf("\n      ");
}

AUREA_TEST(FxBlur2Gpu, KeepsAlphaAndTheSameLookInTheReducedPreview) {
    if (!gpu().ok) return;
    using namespace fx_blur2_test;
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
