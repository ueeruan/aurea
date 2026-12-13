// Lote Transições 3 (SwishPan, CardFlip, Swish3D): cada efeito contra a referência medida no After Effects,
// com a imagem do lote 1.1.5 (fx115_test::fixture) na frente e ela espelhada, com os
// canais trocados, como camada de fundo. Dez pontos por caso, cor codificada x 10000;
// erro em níveis 0..255. Limite por caso = pior medido × 1,3 + 1 (LOTE_*.md).
namespace fx_motion_tr_test {

using fx115_test::Sample;
struct Case { const char* key; const char* params; Sample points[10]; f32 limit; };

const Case kCases[] = {
    {"aurea.transition.swish_pan_slide", R"j([{"param":"wipe_percent","type":"Float","value":30.0},{"param":"blur_amount","type":"Float","value":)j"
     R"j(0.0}])j",
     {{101,133,8902,3765,1569}, {126,106,8078,4353,7843}, {149,122,4118,5255,7843}, {113,25,4039,2157,1569}, {99,110,9059,9686,7843},
      {195,165,4667,8784,1569}, {83,78,4667,1176,1569}, {292,29,1569,5686,6275}, {219,161,7176,1765,1569}, {283,117,7843,2275,1882}}, 1.56f},
    {"aurea.transition.swish_pan_slide", R"j([{"param":"wipe_percent","type":"Float","value":60.0},{"param":"blur_amount","type":"Float","value":)j"
     R"j(0.0},{"param":"direction","type":"Enum","value":2}])j",
     {{276,42,4706,9490,7843}, {235,116,7843,6196,6745}, {161,166,7843,6431,5098}, {262,44,3216,6510,7843}, {302,145,7843,8196,6275},
      {122,121,1569,7490,6706}, {243,46,1137,1255,1569}, {89,40,2549,8039,1569}, {149,160,1569,7373,6314}, {127,65,8980,1294,7843}}, 1.13f},
    {"aurea.transition.card_flip_spin", R"j([{"param":"amount","type":"Float","value":30.0}])j",
     {{285,80,3020,7843,7843}, {30,114,0,0,0}, {238,80,6118,78,1569}, {291,12,5765,3725,1804}, {268,52,5373,2588,1569},
      {248,85,5098,2275,1569}, {204,130,6039,902,1569}, {277,106,2235,9451,1569}, {200,79,9686,8118,7843}, {28,41,0,0,0}}, 17.17f},
    {"aurea.transition.card_flip_spin", R"j([{"param":"amount","type":"Float","value":70.0},{"param":"spin_direction","type":"Enum","value":2}])j",
     {{46,134,1569,9843,7333}, {44,41,1569,7569,196}, {78,124,1608,2196,2784}, {104,89,7490,7765,4000}, {213,98,7843,118,3373},
      {155,71,1569,4510,745}, {290,43,1569,9725,3490}, {246,38,1569,6314,6471}, {153,112,1569,9412,7882}, {98,55,7843,8824,9765}}, 12.62f},
    {"aurea.transition.swish_3d_move", R"j([{"param":"wipe_percent","type":"Float","value":40.0},{"param":"motion_blur","type":"Float","value":)j"
     R"j(0.0}])j",
     {{62,14,5922,4980,7843}, {89,42,5412,8627,1098}, {204,155,4196,4314,2275}, {19,123,4118,5255,8549}, {131,102,3020,3804,2902},
      {296,74,1882,8627,2784}, {47,139,4039,3490,5490}, {275,53,4039,3373,2824}, {184,110,8863,7373,4118}, {50,13,8980,3647,2235}}, 76.7f},
    {"aurea.transition.swish_3d_move", R"j([{"param":"wipe_percent","type":"Float","value":60.0},{"param":"rotate","type":"Angle","value":30.0})j"
     R"j(,{"param":"z_dist","type":"Float","value":0.3},{"param":"motion_blur","type":"Float","value":0.0}])j",
     {{18,112,5137,1255,1451}, {195,163,7882,6784,3529}, {189,122,8353,7529,8471}, {150,23,5412,2471,3882}, {111,104,6588,4863,3255},
      {216,61,3451,4863,8392}, {49,155,2667,8039,745}, {80,14,3843,9647,5686}, {133,13,1059,3137,3765}, {206,27,6471,5176,6157}}, 213.45f},
};

/// A camada de fundo: a fixture espelhada na horizontal, com (R, G, B) = (B, R, G).
ImagePixels background_fx_motion_tr_test() {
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

} // namespace fx_motion_tr_test

AUREA_TEST(FxMotionTrGpu, MatchesTheMeasuredReference) {
    if (!gpu().ok) return;
    using namespace fx_motion_tr_test;
    Scene scene(320, 180, 30.0);
    scene.comp->set_transparent_background(true);
    const LayerId layer = scene.image(fx115_test::fixture(), 160.0f, 90.0f);
    const LayerId other = scene.image(background_fx_motion_tr_test(), 160.0f, 90.0f);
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
