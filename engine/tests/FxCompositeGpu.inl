// Lote Composição (MathOps e Layer): cada efeito contra a referência medida no After Effects,
// com a imagem do lote 1.1.5 (fx115_test::fixture) na frente e ela espelhada, com os
// canais trocados, como camada de fundo. Dez pontos por caso, cor codificada x 10000;
// erro em níveis 0..255. Limite por caso = pior medido × 1,3 + 1 (LOTE_*.md).
namespace fx_composite_test {

using fx115_test::Sample;
struct Case { const char* key; const char* params; Sample points[10]; f32 limit; };

const Case kCases[] = {
    {"aurea.composite.math_ops_layers", R"j([{"param":"operation","type":"Enum","value":0}])j",
     {{101,133,3882,7490,10000}, {126,106,4706,9686,10000}, {149,122,8667,10000,10000}, {113,25,10000,10000,8157}, {99,110,1843,7647,9333},
      {195,165,10000,10000,5490}, {83,78,5686,10000,7922}, {292,29,4941,10000,9098}, {219,161,9451,9608,10000}, {283,117,4039,9059,10000}}, 1.17f},
    {"aurea.composite.math_ops_layers", R"j([{"param":"operation","type":"Enum","value":2}])j",
     {{276,42,667,7020,2196}, {235,116,2549,706,392}, {161,166,1255,2392,1765}, {262,44,863,3843,3020}, {302,145,5412,2314,78},
      {122,121,3020,2510,275}, {243,46,1216,1333,4353}, {89,40,5020,6275,941}, {149,160,1529,980,2157}, {127,65,0,4627,1020}}, 2.29f},
    {"aurea.composite.math_ops_layers", R"j([{"param":"operation","type":"Enum","value":6}])j",
     {{285,80,39,9686,8706}, {30,114,8941,3961,1216}, {238,80,8157,824,9569}, {291,12,7765,6784,157}, {268,52,7608,9961,1294},
      {248,85,1294,4706,9961}, {204,130,8196,1490,1451}, {277,106,6078,4824,6549}, {200,79,3059,353,7961}, {28,41,2039,1059,8510}}, 2.16f},
    {"aurea.composite.layer_blend_modes", R"j([{"param":"mode","type":"Enum","value":2}])j",
     {{46,134,3176,275,471}, {44,41,6588,1255,1216}, {78,124,157,196,7373}, {104,89,588,4314,588}, {213,98,5686,39,549},
      {155,71,588,157,1098}, {290,43,1961,4510,353}, {246,38,6353,1294,706}, {153,112,5333,5490,1412}, {98,55,627,8549,5608}}, 2.24f},
    {"aurea.composite.layer_blend_modes", R"j([{"param":"mode","type":"Enum","value":5}])j",
     {{62,14,3176,8118,1373}, {89,42,8118,9725,4235}, {204,155,7451,7176,7490}, {19,123,8471,4941,9961}, {131,102,7333,9804,7137},
      {296,74,6353,7490,3961}, {47,139,1176,941,5569}, {275,53,7333,9608,2275}, {184,110,8824,5569,1529}, {50,13,8235,6039,2784}}, 3.55f},
    {"aurea.composite.layer_blend_modes", R"j([{"param":"mode","type":"Enum","value":23}])j",
     {{18,112,8196,5059,7765}, {195,163,1569,8667,5686}, {189,122,6392,4863,5686}, {150,23,1098,1686,2000}, {111,104,1569,3765,5686},
      {216,61,9608,5529,3137}, {49,155,4157,3922,3137}, {80,14,8980,8157,3137}, {133,13,6667,8039,1333}, {206,27,2706,4588,8510}}, 1.2f},
    {"aurea.composite.layer_blend_modes", R"j([{"param":"mode","type":"Enum","value":4},{"param":"fg_opacity","type":"Float","value":0.6},{"param")j"
     R"j(:"result_saturation","type":"Float","value":0.6}])j",
     {{104,64,3412,8667,7843}, {225,149,6235,4118,5647}, {212,100,6314,1412,2392}, {79,115,6078,3176,6392}, {230,18,8314,8235,4941},
      {183,39,1804,1255,5804}, {37,71,2627,1961,5725}, {247,109,2157,4196,5608}, {276,129,1804,3333,3216}, {112,101,2353,6078,4902}}, 1.99f},
};

/// A camada de fundo: a fixture espelhada na horizontal, com (R, G, B) = (B, R, G).
ImagePixels background_fx_composite_test() {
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

} // namespace fx_composite_test

AUREA_TEST(FxCompositeGpu, MatchesTheMeasuredReference) {
    if (!gpu().ok) return;
    using namespace fx_composite_test;
    Scene scene(320, 180, 30.0);
    scene.comp->set_transparent_background(true);
    const LayerId layer = scene.image(fx115_test::fixture(), 160.0f, 90.0f);
    const LayerId other = scene.image(background_fx_composite_test(), 160.0f, 90.0f);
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
        u32 slot = registry->find("background");
        if (slot >= registry->count()) slot = registry->find("source_b");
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
