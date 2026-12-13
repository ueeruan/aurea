// Lote Transições 2 (dissoluções): cada efeito contra a referência medida no After Effects,
// com a imagem do lote 1.1.5 (fx115_test::fixture) na frente e ela espelhada, com os
// canais trocados, como camada de fundo. Dez pontos por caso, cor codificada x 10000;
// erro em níveis 0..255. Limite por caso = pior medido × 1,3 + 1 (LOTE_DISSOLVE.md).
namespace fx_dissolve_test {

using fx115_test::Sample;
struct Case { const char* key; const char* params; Sample points[10]; f32 limit; };

const Case kCases[] = {
    {"aurea.transition.dissolve_luma_pattern", R"j([{"param":"dissolve_percent","type":"Float","value":50.0}])j",
     {{101,133,1569,3922,6431}, {126,106,1569,8980,6196}, {149,122,1569,9569,7725}, {113,25,7843,6196,6588}, {99,110,1569,5490,1490},
      {195,165,7843,7529,3922}, {83,78,1569,6118,78}, {292,29,1569,5451,1255}, {219,161,7843,4392,8471}, {283,117,1569,6588,5804}}, 1.15f},
    {"aurea.transition.dissolve_luma_pattern", R"j([{"param":"dissolve_percent","type":"Float","value":40.0},{"param":"use_luma_of","type":"Enum","valu)j"
     R"j(e":1},{"param":"softness","type":"Float","value":0.2}])j",
     {{276,42,4235,8392,7843}, {235,116,3255,6980,1569}, {161,166,8039,2863,7843}, {262,44,5176,4667,7333}, {302,145,7216,4510,1294},
      {122,121,6706,6235,1765}, {243,46,7725,1843,7843}, {89,40,7333,8627,4471}, {149,160,9922,1333,7843}, {127,65,7569,7647,6510}}, 2.16f},
    {"aurea.transition.dissolve_film_gamma", R"j([{"param":"dissolve_percent","type":"Float","value":40.0}])j",
     {{285,80,980,6863,7529}, {30,114,7647,5529,2745}, {238,80,6667,2745,6275}, {291,12,6196,6745,1255}, {268,52,6000,8118,2902},
      {248,85,3373,4824,8745}, {204,130,6706,2824,3176}, {277,106,5020,4549,5176}, {200,79,7608,7255,6902}, {28,41,5137,2275,7333}}, 2.04f},
    {"aurea.transition.dissolve_film_gamma", R"j([{"param":"dissolve_percent","type":"Float","value":60.0},{"param":"gamma","type":"Float","value":3.)j"
     R"j(0}])j",
     {{46,134,6824,2235,2784}, {44,41,8078,3922,6745}, {78,124,1412,1686,8824}, {104,89,6627,7020,3333}, {213,98,7647,2078,3176},
      {155,71,2902,4078,5804}, {290,43,6667,6745,2078}, {246,38,7961,7137,3961}, {153,112,7451,7725,7725}, {98,55,3137,9373,7451}}, 2.08f},
    {"aurea.transition.dissolve_blur_cross", R"j([{"param":"dissolve_percent","type":"Float","value":30.0},{"param":"blur_amount","type":"Float","val)j"
     R"j(ue":40.0},{"param":"blur_filter","type":"Enum","value":0}])j",
     {{62,14,7373,4196,5098}, {89,42,5490,7137,3569}, {204,155,3961,7529,4784}, {19,123,7373,4902,4784}, {131,102,3529,3294,3922},
      {296,74,1725,4078,4431}, {47,139,4157,1137,6078}, {275,53,3686,7961,3725}, {184,110,7725,6549,3490}, {50,13,5961,3373,3412}}, 2.27f},
    {"aurea.transition.dissolve_waves_warp", R"j([{"param":"dissolve_percent","type":"Float","value":40.0}])j",
     {{18,112,7255,4667,8510}, {195,163,4000,8510,6510}, {189,122,7686,3176,6627}, {150,23,4078,2588,1804}, {111,104,3412,6353,6196},
      {216,61,8196,7020,8510}, {49,155,2902,7451,5294}, {80,14,6078,6431,6039}, {133,13,1333,5922,3020}, {206,27,6392,5216,7882}}, 56.01f},
    {"aurea.transition.dissolve_vortex_warp", R"j([{"param":"dissolve_percent","type":"Float","value":40.0}])j",
     {{104,64,3647,5569,5922}, {225,149,5176,6667,5333}, {212,100,8902,4039,5804}, {79,115,6196,7804,2000}, {230,18,2392,6784,4314},
      {183,39,5137,4275,1804}, {37,71,6078,2392,6549}, {247,109,2353,6157,8588}, {276,129,3373,4235,2000}, {112,101,667,5020,5333}}, 104.99f},
    {"aurea.transition.dissolve_puddle_rings", R"j([{"param":"dissolve_percent","type":"Float","value":40.0}])j",
     {{98,55,4235,9098,7686}, {205,39,7569,5686,4039}, {134,77,3804,4588,7765}, {161,51,4314,3176,1020}, {80,130,2902,196,2314},
      {159,151,6706,4353,7451}, {154,137,7373,8824,5373}, {248,30,5412,3294,7137}, {252,134,3451,1765,4706}, {196,14,3294,4078,4627}}, 51.71f},
};

/// A camada de fundo: a fixture espelhada na horizontal, com (R, G, B) = (B, R, G).
ImagePixels background() {
    const ImagePixels f = fx115_test::fixture();
    ImagePixels p = f;
    for (u32 y = 0; y < f.height; ++y)
        for (u32 x = 0; x < f.width; ++x) {
            const u8* s = &f.rgba[(static_cast<usize>(y) * f.width + (f.width - 1 - x)) * 4];
            u8* d = &p.rgba[(static_cast<usize>(y) * f.width + x) * 4];
            d[0] = s[2]; d[1] = s[0]; d[2] = s[1]; d[3] = s[3];
        }
    return p;
}

} // namespace fx_dissolve_test

AUREA_TEST(FxDissolveGpu, MatchesTheMeasuredReference) {
    if (!gpu().ok) return;
    using namespace fx_dissolve_test;
    Scene scene(320, 180, 30.0);
    scene.comp->set_transparent_background(true);
    const LayerId layer = scene.image(fx115_test::fixture(), 160.0f, 90.0f);
    const LayerId other = scene.image(background(), 160.0f, 90.0f);
    scene.comp->layer(other)->visible = false;
    scene.comp->reorder_layer(layer, scene.comp->order().size() - 1);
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
        const u32 slot = registry->find("background");
        AUREA_CHECK(slot < registry->count());
        effect.params[slot].constant.ref = other.pack();
        effect.params[slot].constant.v[0] = static_cast<f32>(other.index);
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
        std::printf("\n      %-40s medio %.3f maximo %.3f", c.key, mean, worst);
        AUREA_CHECK_MSG(worst < c.limit, c.key);
    }
    std::printf("\n      ");
}
