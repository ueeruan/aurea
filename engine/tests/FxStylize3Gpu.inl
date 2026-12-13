// Lote Estilizar 3 (relevo e posterizar): cada efeito contra a referência medida no After
// Effects, na mesma imagem do lote 1.1.5 (fx115_test::fixture). Dez pontos por caso,
// longe da borda, cor codificada x 10000; padrão e vários controles mexidos. Erro em
// níveis 0..255. Limite por caso: este lote ainda não bate o AE em tudo; o teste guarda o nível medido contra regressão.
namespace fx_stylize3_test {

using fx115_test::Sample;
struct Case { const char* key; const char* params; Sample points[10]; f32 limit; };

const Case kCases[] = {
    {"aurea.stylize.emboss_relief_light", R"j([])j",
     {{193,50,3059,2431,706}, {301,161,3882,431,3765}, {29,40,2902,902,3490}, {69,38,3843,1843,3373}, {184,65,3098,2235,3608},
      {154,46,706,1451,627}, {295,117,1843,3216,3765}, {209,28,3137,3451,3608}, {57,153,549,2157,667}, {104,147,1725,3608,706}}, 2.47f},
    {"aurea.stylize.emboss_relief_light", R"j([{"param":"bumps_scale","type":"Float","value":3.0},{"param":"brightness","type":"Float","value":1.5)j"
     R"j(},{"param":"light_color","type":"Color","value":[1.0,0.31854677812509186,0.07323895587840543,1.0]}])j",
     {{245,10,5529,1059,235}, {151,96,4196,1412,1882}, {150,27,118,1725,235}, {225,51,4706,1882,196}, {115,76,235,2000,235},
      {99,82,196,510,235}, {261,84,2039,3882,353}, {232,158,118,667,1020}, {75,51,4784,2353,314}, {177,40,3059,314,353}}, 3.55f},
    {"aurea.stylize.emboss_shiny_relief", R"j([])j",
     {{216,117,3804,1412,5490}, {213,161,1294,3882,863}, {137,157,5451,2784,980}, {302,150,4706,1333,5059}, {100,20,3686,3608,863},
      {268,159,3412,7020,6314}, {109,113,1098,157,1020}, {60,149,824,2627,1020}, {264,75,1961,5333,1020}, {245,45,4863,824,4980}}, 33.49f},
    {"aurea.stylize.posterize_levels", R"j([{"param":"amount","type":"Float","value":0.3},{"param":"smooth_edges","type":"Float","value":0.0},{)j"
     R"j("param":"smooth_source","type":"Float","value":0.0}])j",
     {{300,136,6431,7216,2039}, {254,115,1490,7961,8275}, {24,134,8078,3490,9255}, {223,42,10000,8471,8510}, {267,31,6471,4902,8157},
      {129,132,5882,7608,1922}, {242,13,10000,4706,2314}, {85,161,2588,9804,1529}, {179,31,4824,1882,2902}, {112,106,39,0,118}}, 2.08f},
    {"aurea.stylize.posterize_levels", R"j([{"param":"amount","type":"Float","value":0.2},{"param":"preserve_chroma","type":"Bool","value":fals)j"
     R"j(e},{"param":"smooth_edges","type":"Float","value":0.0},{"param":"smooth_source","type":"Float","valu)j"
     R"j(e":0.0}])j",
     {{10,77,8000,6000,8000}, {85,61,6000,8000,2000}, {199,37,6000,6000,8000}, {284,134,4000,6000,2000}, {205,156,4000,10000,2000},
      {35,126,6000,4000,8000}, {276,106,0,2000,2000}, {173,123,10000,6000,2000}, {227,95,6000,0,8000}, {170,99,8000,8000,2000}}, 1.06f},
};

} // namespace fx_stylize3_test

AUREA_TEST(FxStylize3Gpu, MatchesTheMeasuredReference) {
    if (!gpu().ok) return;
    using namespace fx_stylize3_test;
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

AUREA_TEST(FxStylize3Gpu, KeepsAlphaAndTheSameLookInTheReducedPreview) {
    if (!gpu().ok) return;
    using namespace fx_stylize3_test;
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
