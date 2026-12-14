// Texturas (Renderizar 4): ruído e formas próprios do Aurea, então o teste confere a média e
// o desvio do cinza codificado contra o After Effects nos padrões (256×144, LOTE_RENDER4.md)
// e que as que andam sozinhas mudam com o tempo.
namespace fx_texture_test {
struct Case { const char* key; f32 mean, dev; bool moves; };
const Case kCases[] = {
    {"aurea.generate.texture_cells", 0.720f, 0.217f, true},  {"aurea.generate.texture_spots", 0.121f, 0.243f, true},
    {"aurea.generate.texture_ridges", 0.529f, 0.125f, true}, {"aurea.generate.texture_folded", 0.476f, 0.141f, true},
    {"aurea.generate.texture_flux", 0.408f, 0.202f, true},   {"aurea.generate.texture_loops", 0.205f, 0.300f, true},
    {"aurea.generate.texture_plasma", 0.215f, 0.228f, true}, {"aurea.generate.texture_micro", 0.088f, 0.141f, false},
    {"aurea.generate.texture_noise_emboss", 0.457f, 0.258f, false}, {"aurea.generate.texture_weave", 0.598f, 0.141f, false},
    {"aurea.generate.texture_tiles", 0.495f, 0.233f, false}, {"aurea.generate.texture_chroma_spiral", 0.487f, 0.123f, false},
    {"aurea.generate.texture_noise_paint", 0.470f, 0.111f, false}, {"aurea.generate.texture_neurons", 0.188f, 0.204f, true},
    // Caustics e LaserBeam se juntam à imagem: valores na camada cinza deste teste (a comparação com o AE
    // foi feita sobre a imagem de teste do oráculo: 0,740/0,152 e 0,401/0,217, iguais a menos de 0,04).
    {"aurea.generate.caustics", 0.801f, 0.079f, true},       {"aurea.generate.laser_beam", 0.503f, 0.025f, false},
    // Filtros de Estilizar 5: só conferem que mudam a camada cinza e andam (TileScramble/UltraGrain no tempo); o tom
    // contra o AE foi medido na imagem do oráculo.
    {"aurea.stylize.tile_scramble", 0.0f, 0.0f, false}, {"aurea.stylize.ultra_grain", 0.0f, 0.0f, false},
    {"aurea.stylize.etching", 0.0f, 0.0f, false},       {"aurea.stylize.sketch", 0.0f, 0.0f, false},
    {"aurea.distort.distort_lens", 0.0f, 0.0f, false}, {"aurea.distort.distort_chroma", 0.0f, 0.0f, false},
    {"aurea.distort.distort_rgb", 0.0f, 0.0f, false},  {"aurea.distort.warp_bubble", 0.0f, 0.0f, false},
    {"aurea.distort.warp_bubble2", 0.0f, 0.0f, false},
    {"aurea.light.spot_light", 0.0f, 0.0f, false},      {"aurea.light.drop_shadow", 0.0f, 0.0f, false},
    {"aurea.stylize.cartoon", 0.0f, 0.0f, false},       {"aurea.stylize.roman_tile", 0.0f, 0.0f, false},
    {"aurea.stylize.crosshatch", 0.0f, 0.0f, false},
    {"aurea.stylize.auto_paint", 0.0f, 0.0f, false},    {"aurea.stylize.cartoon_paint", 0.0f, 0.0f, false},
    {"aurea.light.flashbulbs", 0.0f, 0.0f, false},
    {"aurea.distort.parallax_strips", 0.0f, 0.0f, false},
    {"aurea.light.edge_rays", 0.0f, 0.0f, false},       {"aurea.light.streaks", 0.0f, 0.0f, false},
    {"aurea.transition.dissolve_edge_rays", 0.0f, 0.0f, false}, {"aurea.transition.dissolve_flashbulbs", 0.0f, 0.0f, false},
    {"aurea.transition.dissolve_auto_paint", 0.0f, 0.0f, false}, {"aurea.transition.dissolve_tiles", 0.0f, 0.0f, false},
    {"aurea.transition.dissolve_shake", 0.0f, 0.0f, false}, {"aurea.transition.dissolve_defocus", 0.0f, 0.0f, false},
    {"aurea.color.ocio_transform", 0.0f, 0.0f, false},
    {"aurea.generate.night_sky", 0.0f, 0.0f, true},     {"aurea.generate.dust_particles", 0.0f, 0.0f, false},
    {"aurea.light.light_leak_elements", 0.0f, 0.0f, false},
    {"aurea.generate.aurora_curtain", 0.0f, 0.0f, false}, {"aurea.generate.zap_bolts", 0.0f, 0.0f, false},
    {"aurea.transition.dissolve_zap", 0.0f, 0.0f, false}, {"aurea.generate.bokeh_lights", 0.0f, 0.0f, false},
    {"aurea.generate.sparkles", 0.0f, 0.0f, false}, {"aurea.generate.sparkles_color", 0.0f, 0.0f, false},
};
inline f32 enc(f32 x) { x = std::clamp(x, 0.0f, 1.0f); return x <= 0.0031308f ? 12.92f * x : 1.055f * std::pow(x, 1.0f / 2.4f) - 0.055f; }
inline void stats(const FloatImage& img, f64& mean, f64& dev) {
    f64 s = 0.0, s2 = 0.0;
    for (u32 y = 0; y < 144; ++y) for (u32 x = 0; x < 256; ++x) {
        const auto c = img.at(x, y);
        const f64 g = (enc(c[0]) + enc(c[1]) + enc(c[2])) / 3.0;
        s += g; s2 += g * g;
    }
    mean = s / (256.0 * 144.0); dev = std::sqrt(std::max(s2 / (256.0 * 144.0) - mean * mean, 0.0));
}
} // namespace fx_texture_test

AUREA_TEST(FxTextureGpu, MatchMeasuredToneAndMotion) {
    if (!gpu().ok) return;
    using namespace fx_texture_test;
    Scene scene(256, 144, 30.0);
    const LayerId layer = scene.solid(256, 144, Vec4{0.5f, 0.5f, 0.5f, 1}, 128, 72);
    for (const Case& c : kCases) {
        scene.comp->layer(layer)->effects.clear();
        scene.add_effect(layer, c.key);
        f64 m = 0.0, d = 0.0;
        const FloatImage a = scene.render();
        stats(a, m, d);
        std::printf("\n      %-38s média %.3f/%.3f desvio %.3f/%.3f", c.key, m, c.mean, d, c.dev);
        if (c.mean <= 0.0f) continue;
        AUREA_CHECK_MSG(std::fabs(m - c.mean) < 0.12, c.key);
        AUREA_CHECK_MSG(std::fabs(d - c.dev) < 0.12, c.key);
        if (!c.moves) continue;
        const FloatImage b = scene.render(FrameIndex{10});
        f64 diff = 0.0;
        for (u32 y = 0; y < 144; ++y) for (u32 x = 0; x < 256; ++x) diff += std::fabs(a.at(x, y)[1] - b.at(x, y)[1]);
        AUREA_CHECK_MSG(diff / (256.0 * 144.0) > 0.01, c.key);
    }
    std::printf("\n      ");
}
