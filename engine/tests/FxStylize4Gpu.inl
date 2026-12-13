// Lote Estilizar 4 (meio-tom e linhas): cada efeito contra a referência medida no After
// Effects, na mesma imagem do lote 1.1.5 (fx115_test::fixture). Dez pontos por caso,
// longe da borda, cor codificada x 10000; padrão e vários controles mexidos. Erro em
// níveis 0..255. Limite por caso: este lote ainda não bate o AE em tudo; o teste guarda o nível medido contra regressão.
namespace fx_stylize4_test {

using fx115_test::Sample;
struct Case { const char* key; const char* params; Sample points[10]; f32 limit; };

const Case kCases[] = {
    {"aurea.stylize.halftone_dots_mono", R"j([{"param":"dots_frequency","type":"Float","value":24.0},{"param":"dots_angle","type":"Angle","value")j"
     R"j(:0.0},{"param":"dots_sharpness","type":"Float","value":1.0}])j",
     {{193,50,8824,8824,8824}, {301,161,8314,8314,8314}, {29,40,3765,3765,3765}, {69,38,6392,6392,6392}, {184,65,4510,4510,4510},
      {154,46,1490,1490,1490}, {295,117,3020,3020,3020}, {209,28,10000,10000,10000}, {57,153,549,549,549}, {104,147,6078,6078,6078}}, 11.93f},
    {"aurea.stylize.scan_lines_color", R"j([])j",
     {{245,10,8941,275,78}, {151,96,3098,1294,6353}, {150,27,0,3294,471}, {225,51,9451,6118,745}, {115,76,196,9882,1216},
      {99,82,1529,9412,9490}, {261,84,0,6078,0}, {232,158,0,549,5255}, {75,51,6863,5490,745}, {177,40,2980,235,745}}, 2.63f},
    {"aurea.stylize.scan_lines_mono", R"j([{"param":"lines_frequency","type":"Float","value":20.0},{"param":"lines_angle","type":"Angle","valu)j"
     R"j(e":30.0},{"param":"color1","type":"Color","value":[1.0,0.6038273388553378,0.033104766570885055,1.0]})j"
     R"j(])j",
     {{216,117,1765,1412,353}, {213,161,1137,902,196}, {137,157,7216,5765,1412}, {302,150,5922,4706,1176}, {100,20,235,196,39},
      {268,159,10000,8000,2000}, {109,113,549,431,78}, {60,149,2510,2000,471}, {264,75,6235,4980,1216}, {245,45,5608,4471,1098}}, 2.2f},
    {"aurea.stylize.scan_lines_color", R"j([{"param":"lines_frequency","type":"Float","value":20.0},{"param":"lines_sharpness","type":"Float",")j"
     R"j(value":3.0},{"param":"shift_red","type":"Float","value":0.3}])j",
     {{300,136,0,10000,1216}, {254,115,275,3059,3882}, {24,134,10000,1882,10000}, {223,42,8627,3765,3882}, {267,31,5961,6235,10000},
      {129,132,8235,2353,0}, {242,13,10000,0,0}, {85,161,0,10000,1216}, {179,31,2549,235,1216}, {112,106,0,0,0}}, 2.09f},
};

} // namespace fx_stylize4_test

AUREA_TEST(FxStylize4Gpu, MatchesTheMeasuredReference) {
    if (!gpu().ok) return;
    using namespace fx_stylize4_test;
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

AUREA_TEST(FxStylize4Gpu, KeepsAlphaAndTheSameLookInTheReducedPreview) {
    if (!gpu().ok) return;
    using namespace fx_stylize4_test;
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
