// Lote Transições 4 (DissolveGlow): cada efeito contra a referência medida no After Effects,
// com a imagem do lote 1.1.5 (fx115_test::fixture) na frente e ela espelhada, com os
// canais trocados, como camada de fundo. Dez pontos por caso, cor codificada x 10000;
// erro em níveis 0..255. Limite por caso = pior medido × 1,3 + 1 (LOTE_*.md).
namespace fx_dglow_test {

using fx115_test::Sample;
struct Case { const char* key; const char* params; Sample points[10]; f32 limit; };

const Case kCases[] = {
    {"aurea.transition.dissolve_glow_flash", R"j([{"param":"dissolve_percent","type":"Float","value":15.0}])j",
     {{101,133,6392,8157,9333}, {126,106,7137,7294,9333}, {149,122,9569,9490,9333}, {113,25,8275,9725,7373}, {99,110,5059,7882,9294},
      {195,165,8431,10000,7373}, {83,78,8039,10000,9333}, {292,29,7020,8863,9294}, {219,161,6039,8510,7255}, {283,117,6235,7569,9294}}, 2.24f},
    {"aurea.transition.dissolve_glow_flash", R"j([{"param":"dissolve_percent","type":"Float","value":35.0}])j",
     {{276,42,10000,10000,10000}, {235,116,10000,10000,10000}, {161,166,10000,10000,10000}, {262,44,10000,10000,10000}, {302,145,10000,10000,10000},
      {122,121,10000,10000,10000}, {243,46,10000,10000,10000}, {89,40,10000,10000,10000}, {149,160,10000,10000,10000}, {127,65,10000,10000,10000}}, 1.0f},
    {"aurea.transition.dissolve_glow_flash", R"j([{"param":"dissolve_percent","type":"Float","value":65.0},{"param":"glow_brightness","type":"Float",)j"
     R"j("value":3.0}])j",
     {{285,80,8431,10000,9647}, {30,114,9569,7451,8706}, {238,80,9569,8863,9922}, {291,12,9412,9608,6157}, {268,52,9569,10000,8863},
      {248,85,8392,9255,10000}, {204,130,9529,8471,9137}, {277,106,9451,9804,9765}, {200,79,8196,6980,9412}, {28,41,8118,7333,9137}}, 3.4f},
    {"aurea.transition.dissolve_glow_flash", R"j([{"param":"dissolve_percent","type":"Float","value":25.0},{"param":"glow_color","type":"Color","valu)j"
     R"j(e":[1.0,0.31854677812509186,0.07323895587840543,1.0]}])j",
     {{46,134,10000,8039,4510}, {44,41,10000,7294,4471}, {78,124,8549,7765,8588}, {104,89,8549,8902,4431}, {213,98,10000,8000,4471},
      {155,71,10000,7216,8588}, {290,43,8863,8784,4392}, {246,38,10000,7608,4471}, {153,112,10000,9020,4471}, {98,55,10000,9804,8588}}, 2.32f},
};

/// A camada de fundo: a fixture espelhada na horizontal, com (R, G, B) = (B, R, G).
ImagePixels background_fx_dglow_test() {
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

} // namespace fx_dglow_test

AUREA_TEST(FxDissolveGlowGpu, MatchesTheMeasuredReference) {
    if (!gpu().ok) return;
    using namespace fx_dglow_test;
    Scene scene(320, 180, 30.0);
    scene.comp->set_transparent_background(true);
    const LayerId layer = scene.image(fx115_test::fixture(), 160.0f, 90.0f);
    const LayerId other = scene.image(background_fx_dglow_test(), 160.0f, 90.0f);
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
