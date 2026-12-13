// Cortinas de ruído (Blobs, Clouds, Cells, Weave, Pointalize, Bubble): o ruído é próprio
// do Aurea, então o teste confere o RITMO — a fração do fundo revelada em cada progresso
// contra a medida no After Effects (branco sobre preto, 256×144, LOTE_WIPES2.md).
namespace fx_wipe_noise_test {
struct Case { const char* key; f32 frac[5]; f32 tol; };
const Case kCases[] = {
    {"aurea.transition.wipe_blobs_noise", {0.001f, 0.099f, 0.475f, 0.867f, 0.995f}, 0.12f},
    {"aurea.transition.wipe_clouds_noise", {0.000f, 0.083f, 0.437f, 0.917f, 1.000f}, 0.12f},
    {"aurea.transition.wipe_cells_grow", {0.003f, 0.038f, 0.145f, 0.382f, 0.782f}, 0.22f},
    {"aurea.transition.wipe_weave_strands", {0.007f, 0.140f, 0.616f, 0.944f, 0.999f}, 0.12f},
    {"aurea.transition.wipe_pointalize_cells", {0.007f, 0.188f, 0.509f, 0.837f, 0.971f}, 0.15f},
    {"aurea.transition.wipe_bubble_front", {0.036f, 0.261f, 0.500f, 0.739f, 0.964f}, 0.06f},
    {"aurea.transition.wipe_flux_noise", {0.007f, 0.124f, 0.607f, 0.963f, 1.000f}, 0.12f},
    {"aurea.transition.wipe_plasma_noise", {0.015f, 0.168f, 0.485f, 0.847f, 0.986f}, 0.12f},
};
} // namespace fx_wipe_noise_test

AUREA_TEST(FxWipeNoiseGpu, RevealsAtTheMeasuredPace) {
    if (!gpu().ok) return;
    using namespace fx_wipe_noise_test;
    Scene scene(256, 144, 30.0);
    scene.comp->set_transparent_background(true);
    const LayerId layer = scene.solid(256, 144, Vec4{1, 1, 1, 1}, 128, 72);
    const f32 pcts[5] = {10, 30, 50, 70, 90};
    for (const Case& c : kCases) {
        scene.comp->layer(layer)->effects.clear();
        EffectInstance& fx = scene.add_effect(layer, c.key);
        const ParameterRegistry* r = gpu().effects.params(fx.type);
        AUREA_CHECK_MSG(r != nullptr, c.key);
        if (!r) continue;
        std::printf("\n      %-40s", c.key);
        for (u32 k = 0; k < 5; ++k) {
            fx.params[r->find("wipe_percent")].constant = ParamValue::scalar(pcts[k]);
            const FloatImage img = scene.render();
            f64 a = 0.0;
            for (u32 y = 0; y < 144; ++y) for (u32 x = 0; x < 256; ++x) a += img.at(x, y)[3];
            const f32 frac = 1.0f - static_cast<f32>(a / (256.0 * 144.0));
            std::printf(" %.2f/%.2f", frac, c.frac[k]);
            AUREA_CHECK_MSG(std::fabs(frac - c.frac[k]) < c.tol, c.key);
        }
    }
    std::printf("\n      ");
}
