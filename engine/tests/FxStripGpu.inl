// Lote Faixas (StripSlide, StripSlideTransition): cada efeito contra a referência medida no After Effects,
// com a imagem do lote 1.1.5 (fx115_test::fixture) na frente e ela espelhada, com os
// canais trocados, como camada de fundo. Dez pontos por caso, cor codificada x 10000;
// erro em níveis 0..255. Limite por caso = pior medido × 1,3 + 1 (LOTE_*.md).
namespace fx_strip_test {

using fx115_test::Sample;
struct Case { const char* key; const char* params; Sample points[10]; f32 limit; };

const Case kCases[] = {
    {"aurea.stylize.strip_slide_off", R"j([{"param":"amount","type":"Float","value":0.35},{"param":"motion_blur","type":"Float","value":0.0}])j",
     {{101,133,2314,3569,7843}, {126,106,3137,706,7843}, {149,122,7098,8157,7843}, {113,25,7843,6196,6588}, {99,110,275,2157,7843},
      {195,165,4118,9961,1569}, {83,78,4118,9843,7843}, {292,29,1569,5451,1255}, {219,161,1608,5216,1569}, {283,117,2471,2471,7843}}, 1.12f},
    {"aurea.stylize.strip_slide_off", R"j([{"param":"amount","type":"Float","value":0.5},{"param":"motion_blur","type":"Float","value":0.0},{")j"
     R"j(param":"order","type":"Enum","value":3},{"param":"speed","type":"Float","value":4.0}])j",
     {{276,42,1569,8353,2824}, {235,116,7843,1020,2510}, {161,166,8039,2863,7843}, {262,44,1569,9843,3843}, {302,145,7333,2196,1569},
      {122,121,7843,7333,1882}, {243,46,1569,7451,5569}, {89,40,235,5490,7843}, {149,160,9922,1333,7843}, {127,65,7843,7686,6706}}, 2.25f},
    {"aurea.transition.strip_slide_reveal", R"j([{"param":"amount","type":"Float","value":40.0},{"param":"motion_blur","type":"Float","value":0.0},{)j"
     R"j("param":"style","type":"Enum","value":2}])j",
     {{285,80,196,3961,7843}, {30,114,7529,6745,1569}, {238,80,5725,980,1569}, {291,12,7843,4235,588}, {268,52,7843,9922,4196},
      {248,85,4157,4745,7843}, {204,130,5804,2039,1569}, {277,106,902,2039,1569}, {200,79,9725,9373,7843}, {28,41,1569,2549,6471}}, 1.15f},
    {"aurea.transition.strip_slide_reveal", R"j([{"param":"amount","type":"Float","value":55.0},{"param":"motion_blur","type":"Float","value":0.0},{)j"
     R"j("param":"style","type":"Enum","value":1},{"param":"strip_size","type":"Float","value":0.2}])j",
     {{46,134,4078,1137,1569}, {44,41,7843,4431,7961}, {78,124,1098,1216,7843}, {104,89,7843,7725,3922}, {213,98,7255,2824,1569},
      {155,71,1569,4863,1412}, {290,43,7843,6784,2314}, {246,38,7843,8431,4667}, {153,112,6784,6588,1569}, {98,55,1569,9686,7137}}, 1.11f},
};

/// A camada de fundo: a fixture espelhada na horizontal, com (R, G, B) = (B, R, G).
ImagePixels background_fx_strip_test() {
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

} // namespace fx_strip_test

AUREA_TEST(FxStripGpu, MatchesTheMeasuredReference) {
    if (!gpu().ok) return;
    using namespace fx_strip_test;
    Scene scene(320, 180, 30.0);
    scene.comp->set_transparent_background(true);
    const LayerId layer = scene.image(fx115_test::fixture(), 160.0f, 90.0f);
    const LayerId other = scene.image(background_fx_strip_test(), 160.0f, 90.0f);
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
        if (slot >= registry->count()) slot = registry->find("to");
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
