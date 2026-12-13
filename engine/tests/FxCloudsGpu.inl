// Nuvens (Renderizar 3): o ruído é próprio do Aurea, então o teste confere a média e o
// desvio do cinza codificado contra o After Effects nos padrões (256×144, LOTE_RENDER3.md)
// e que as nuvens andam com o tempo.
namespace fx_clouds_test {
struct Case { const char* key; f32 mean, dev; };
const Case kCases[] = {
    {"aurea.generate.clouds_noise", 0.542f, 0.145f},        {"aurea.generate.clouds_color_smooth", 0.499f, 0.079f},
    {"aurea.generate.clouds_mult_color", 0.422f, 0.124f},   {"aurea.generate.clouds_psyko", 0.448f, 0.337f},
    {"aurea.generate.clouds_vortex", 0.499f, 0.167f},       {"aurea.generate.clouds_perspective", 0.529f, 0.174f},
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
} // namespace fx_clouds_test

AUREA_TEST(FxCloudsGpu, MatchMeasuredToneAndDrift) {
    if (!gpu().ok) return;
    using namespace fx_clouds_test;
    Scene scene(256, 144, 30.0);
    const LayerId layer = scene.solid(256, 144, Vec4{0.5f, 0.5f, 0.5f, 1}, 128, 72);
    for (const Case& c : kCases) {
        scene.comp->layer(layer)->effects.clear();
        scene.add_effect(layer, c.key);
        f64 m = 0.0, d = 0.0;
        const FloatImage a = scene.render();
        stats(a, m, d);
        std::printf("\n      %-38s média %.3f/%.3f desvio %.3f/%.3f", c.key, m, c.mean, d, c.dev);
        AUREA_CHECK_MSG(std::fabs(m - c.mean) < 0.07, c.key);
        AUREA_CHECK_MSG(std::fabs(d - c.dev) < 0.04, c.key);
        const FloatImage b = scene.render(FrameIndex{30});
        f64 diff = 0.0;
        for (u32 y = 0; y < 144; ++y) for (u32 x = 0; x < 256; ++x) diff += std::fabs(a.at(x, y)[1] - b.at(x, y)[1]);
        AUREA_CHECK_MSG(diff / (256.0 * 144.0) > 0.01, c.key);
    }
    std::printf("\n      ");
}
