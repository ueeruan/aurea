// 1.2.6: o Flare 3D respeita a profundidade da cena (relato de 24/12/2026: "não
// fica atrás dos 3D"), não parte o grupo 3D e tem oito estilos novos.
namespace flare_test {

constexpr u32 kStyle = 6, kOcclusion = 12;

struct Shot {
    f32 z = 0.0f;              ///< Z da luz (o cubo tem o centro em 0; menor = mais perto da câmera)
    u32 occlusion = 0, style = 5;
    Vec2 at{160, 90};
    bool flareFirst = false;   ///< flare embaixo do cubo na pilha
    bool lit = true, preview = false;   ///< lit = false: a mesma cena com o flare em brilho 0
    f32 size = 60.0f;
};

void set_param(Layer& l, u32 p, f32 v) { l.effects[0].params[p].constant = ParamValue::scalar(v); }

u64 cube(Scene3DRig& rig, Vec3 at, f32 scale = 1.0f) {
    const auto id = rig.e.add_shape3d(static_cast<u32>(aurea::scene3d::Shape3DKind::Cube), "Cubo");
    AUREA_CHECK(id.ok());
    if (!id.ok()) return 0;
    Layer* l = current_comp(rig.e)->layer(LayerId::unpack(*id));
    l->transform.position = at;
    l->transform.scale = Vec3{scale, scale, scale};
    l->transform.rotation = Vec3{0, 0, 0};
    return *id;
}

u64 flare(Scene3DRig& rig, const Shot& s) {
    const auto id = rig.e.add_light(Engine::kAddLightFlare);
    AUREA_CHECK(id.ok());
    if (!id.ok()) return 0;
    Layer* l = current_comp(rig.e)->layer(LayerId::unpack(*id));
    l->transform.position = Vec3{s.at.x, s.at.y, s.z};
    l->light.intensity = 0.0f;   // só o flare: a luz dele não clareia o cubo nas medidas
    set_param(*l, kStyle, static_cast<f32>(s.style));
    set_param(*l, kOcclusion, static_cast<f32>(s.occlusion));
    set_param(*l, 3, s.size);
    if (!s.lit) set_param(*l, 2, 0.0f);
    return *id;
}

Image8 render(const Shot& s) {
    Scene3DRig rig(320, 180);
    if (s.flareFirst) flare(rig, s);
    cube(rig, Vec3{160, 90, 0});
    if (!s.flareFirst) flare(rig, s);
    seek_frame(rig.e, 0);
    return rig.capture(320, s.preview);
}

} // namespace flare_test

AUREA_TEST(SceneFlareGpu, ObjectsInFrontHideTheFlare) {
    AUREA_REQUIRE_GPU();
    using namespace flare_test;
    using ao_test::mean_luma;
    for (const bool preview : {false, true}) for (const bool first : {false, true}) for (const u32 style : {0u, 5u, 12u}) {
        Shot s; s.preview = preview; s.flareFirst = first; s.style = style;
        Shot none = s; none.lit = false;
        const Image8 bare = render(none);
        s.z = 200;  const Image8 behind = render(s);
        s.z = -120; const Image8 front = render(s);
        // Miolo do cubo (~80 px de lado) e um ponto do fundo logo ao lado dele.
        const f64 b0 = mean_luma(bare, 145, 75, 175, 105), b1 = mean_luma(behind, 145, 75, 175, 105), b2 = mean_luma(front, 145, 75, 175, 105);
        const f64 o0 = mean_luma(bare, 208, 80, 224, 100), o1 = mean_luma(behind, 208, 80, 224, 100);
        std::printf("    previa %d, embaixo %d, estilo %2u: cubo %.1f, atras %.1f, na frente %.1f; ao lado %.1f -> %.1f\n",
                    preview, first, style, b0, b1, b2, o0, o1);
        AUREA_CHECK(std::fabs(b1 - b0) < 0.6);   // atrás: nada de flare em cima do cubo
        AUREA_CHECK(b2 > b0 + 12.0);             // na frente: aparece por cima
        AUREA_CHECK(o1 > o0 + 0.6);              // atrás: o clarão continua em volta
    }
}

AUREA_TEST(SceneFlareGpu, OcclusionChoiceAndPartialCover) {
    AUREA_REQUIRE_GPU();
    using namespace flare_test;
    using ao_test::mean_luma;
    Shot s; s.z = 200;
    Shot none = s; none.lit = false;
    const Image8 bare = render(none);
    s.occlusion = 1; const Image8 fade = render(s);
    s.occlusion = 2; const Image8 over = render(s);
    AUREA_CHECK(std::fabs(mean_luma(fade, 0, 0, 320, 180) - mean_luma(bare, 0, 0, 320, 180)) < 0.2);
    AUREA_CHECK(mean_luma(over, 145, 75, 175, 105) > mean_luma(bare, 145, 75, 175, 105) + 12.0);
    // A fonte saindo de trás do cubo: a lente acende aos poucos, sem salto.
    s.occlusion = 1;
    f64 previous = 0.0, biggest = 0.0, full = 0.0;
    std::vector<f64> steps;
    for (f32 x = 230; x <= 330; x += 5) {
        s.at = {x, 90};
        const Image8 a = render(s);
        Shot open = s; open.occlusion = 2;
        full = mean_luma(render(open), 0, 0, 320, 180) - mean_luma(bare, 0, 0, 320, 180);
        steps.push_back((mean_luma(a, 0, 0, 320, 180) - mean_luma(bare, 0, 0, 320, 180)) / std::max(full, 1e-3));
    }
    for (const f64 v : steps) { biggest = std::max(biggest, v - previous); AUREA_CHECK(v > previous - 0.02); previous = v; }
    std::printf("    coberta %.3f -> livre %.3f, maior passo %.3f\n", steps.front(), steps.back(), biggest);
    AUREA_CHECK(steps.front() < 0.05); AUREA_CHECK(steps.back() > 0.95); AUREA_CHECK(biggest < 0.7);
}

AUREA_TEST(SceneFlareGpu, FlareBetweenObjectsKeepsThemInOneScene) {
    AUREA_REQUIRE_GPU();
    using namespace flare_test;
    // O cubo de trás fica EM CIMA na pilha: num grupo só, o da frente o cobre.
    auto shot = [](u32 place) {
        Scene3DRig rig(320, 180);
        Shot s; s.at = {30, 20}; s.size = 1;
        if (place == 0) flare(rig, s);
        cube(rig, Vec3{160, 90, -60});
        if (place == 1) flare(rig, s);
        cube(rig, Vec3{190, 90, 160}, 1.2f);
        if (place == 2) flare(rig, s);
        seek_frame(rig.e, 0);
        return rig.capture(320);
    };
    const Image8 bottom = shot(0), middle = shot(1), top = shot(2);
    AUREA_CHECK(middle.rgba == top.rgba);
    AUREA_CHECK(bottom.rgba == top.rgba);
}

// Um objeto que se move na frente de um flare parado: o cache de efeitos por
// camada não pode devolver o recorte antigo.
AUREA_TEST(SceneFlareGpu, MovingObjectUpdatesTheCut) {
    AUREA_REQUIRE_GPU();
    using namespace flare_test;
    using ao_test::mean_luma;
    Scene3DRig rig(320, 180);
    const u64 box = cube(rig, Vec3{60, 90, 0});
    Shot s; s.z = 200; s.at = {190, 90};
    const u64 light = flare(rig, s);
    seek_frame(rig.e, 0);
    for (int i = 0; i < 3; ++i) (void)rig.capture(320, true);
    const Image8 open = rig.capture(320, true);
    current_comp(rig.e)->layer(LayerId::unpack(box))->transform.position = Vec3{185, 90, 0};
    for (int i = 0; i < 3; ++i) (void)rig.capture(320, true);
    const Image8 shut = rig.capture(320, true);
    set_param(*current_comp(rig.e)->layer(LayerId::unpack(light)), 2, 0.0f);
    const Image8 off = rig.capture(320, true);
    const f64 a = mean_luma(shut, 170, 75, 200, 105), b = mean_luma(off, 170, 75, 200, 105);
    std::printf("    livre %.1f, coberto %.1f, sem flare %.1f\n", mean_luma(open, 170, 75, 200, 105), a, b);
    AUREA_CHECK(shut.rgba != open.rgba);
    AUREA_CHECK(std::fabs(a - b) < 0.6);   // nenhum resto do quadro em que a luz estava livre
}

AUREA_TEST(SceneFlareGpu, EveryStyleDraws) {
    AUREA_REQUIRE_GPU();
    using namespace flare_test;
    const char* folder = std::getenv("AUREA_FLARE_DIR");
    std::vector<Image8> seen;
    for (u32 style = 0; style < 17; ++style) {
        Scene3DRig rig(960, 540);
        if (folder) cube(rig, Vec3{400, 290, 0}, 0.9f);
        Shot s; s.style = style; s.size = 100; s.z = folder ? 220.0f : 0.0f; s.at = {folder ? 560.0f : 620.0f, 190.0f};
        flare(rig, s);
        seek_frame(rig.e, 0);
        const Image8 img = rig.capture(960);
        f64 sum = 0; u32 dark = 0, burnt = 0;
        for (u32 y = 0; y < img.height; ++y) for (u32 x = 0; x < img.width; ++x) {
            const u8* p = img.at(x, y); const u32 top = std::max({p[0], p[1], p[2]});
            sum += top; dark += top < 4; burnt += std::min({p[0], p[1], p[2]}) > 250;
        }
        const f64 n = static_cast<f64>(img.width) * img.height;
        std::printf("    estilo %2u: media %.1f, escuro %.0f%%, estourado %.2f%%\n", style, sum / n, 100.0 * dark / n, 100.0 * burnt / n);
        AUREA_CHECK(sum / n > 1.0);
        AUREA_CHECK(burnt / n < 0.06);
        for (const Image8& other : seen) AUREA_CHECK(other.rgba != img.rgba);
        seen.push_back(img);
        if (folder) AUREA_CHECK(write_png(std::string(folder) + "/estilo" + (style < 10 ? "0" : "") + std::to_string(style) + ".png", img));
    }
}
