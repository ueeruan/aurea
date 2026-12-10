// =============================================================================
//  1.1.6 "Cena 3D" (IA): Relevo 3D e Luz volumétrica — um teste por parte.
//  Os mapas de profundidade são sintéticos (injetados no serviço), para medir
//  a geometria e a luz sem depender da rede.
// =============================================================================
#if defined(AUREA_TEST_VULKAN)
#include "aurea/effects/DepthRelief.hpp"
#include <functional>
namespace depth_scene_test {
constexpr u32 kW = 288, kH = 216;   // tamanhos que nenhum outro teste usa (chave do mapa)

void inject(Scene& s, LayerId id, u32 w, u32 h, const std::function<f32(f32, f32)>& nearAt) {
    constexpr u32 n = ai::DepthEstimator::kSize;
    auto map = std::make_shared<ai::DepthMap>();
    map->disparity.resize(static_cast<usize>(n) * n);
    for (u32 y = 0; y < n; ++y) for (u32 x = 0; x < n; ++x)
        map->disparity[static_cast<usize>(y) * n + x] = nearAt((x + 0.5f) / n, (y + 0.5f) / n);
    map->p2 = 0.0f; map->p98 = 1.0f;
    const AssetId assetId = s.comp->layer(id)->source;
    const Asset* asset = s.project.asset(assetId);
    gpu().renderer.depth_analysis_service()->store_image(
        Renderer::foreground_image_key(Renderer::depth_source_key(assetId.pack(), *asset), w, h), map);
}

/// Cinza com uma faixa vermelha na metade da esquerda (perto) e uma azul na
/// da direita (longe).
ImagePixels striped() {
    ImagePixels px = uniform_image(kW, kH, 120, 120, 120);
    for (u32 y = 0; y < kH; ++y) for (u32 x = 0; x < kW; ++x) {
        u8* p = &px.rgba[(static_cast<usize>(y) * kW + x) * 4];
        if (x >= 50 && x < 70) { p[0] = 255; p[1] = 0; p[2] = 0; }
        if (x >= 218 && x < 238) { p[0] = 0; p[1] = 0; p[2] = 255; }
    }
    return px;
}

EffectInstance& relief(Scene& s, LayerId id, f32 depth, f32 tear = 0.0f) {
    s.comp->layer(id)->threeD = true;
    auto& fx = s.add_effect(id, effect_keys::kDepthRelief);
    fx.params[depth_relief::kDepth].constant = ParamValue::scalar(depth);
    fx.params[depth_relief::kFocus].constant = ParamValue::scalar(50.0f);
    fx.params[depth_relief::kTear].constant = ParamValue::scalar(tear);
    fx.params[depth_relief::kSmooth].constant = ParamValue::scalar(0.0f);
    return fx;
}

Layer* camera(Scene& s, f32 dx) {
    const LayerId cam = s.comp->add_layer(LayerKind::Camera, "camera");
    Layer* c = s.comp->layer(cam);
    const auto def = scene3d::default_camera(s.comp->width(), s.comp->height());
    c->start = FrameIndex{0};
    c->end = s.comp->duration();
    c->transform.anchor = Vec3{0, 0, 0};
    c->transform.position = Vec3{def.position.x + dx, def.position.y, def.position.z};
    c->camera.fov = def.fovY * 57.2957795f;
    c->camera.active = true;
    return c;
}

/// Centro x dos pixels de uma cor dominante (0 vermelho, 2 azul); -1 = nenhum.
f32 centroid(const FloatImage& im, u32 channel, u32* count = nullptr) {
    f64 sum = 0; u32 n = 0;
    for (u32 y = 0; y < im.height; ++y) for (u32 x = 0; x < im.width; ++x) {
        const f32* p = im.at(x, y);
        const f32 v = p[channel], o1 = p[(channel + 1) % 3], o2 = p[(channel + 2) % 3];
        if (v > 0.3f && v > o1 * 3 && v > o2 * 3) { sum += x; ++n; }
    }
    if (count) *count = n;
    return n ? static_cast<f32>(sum / n) : -1.0f;
}
} // namespace depth_scene_test

AUREA_TEST(DepthScene3D, ReliefSeenFromTheDefaultCameraCoversTheFlatFrame) {
    AUREA_REQUIRE_GPU();
    using namespace depth_scene_test;
    Scene s(kW, kH);
    const LayerId id = s.image(striped(), kW * 0.5f, kH * 0.5f);
    inject(s, id, kW, kH, [](f32 u, f32) { return u < 0.5f ? 1.0f : 0.0f; });
    auto& fx = relief(s, id, 0.0f);
    const FloatImage flat = s.render();
    fx.params[depth_relief::kDepth].constant = ParamValue::scalar(400.0f);
    const FloatImage deep = s.render();
    f64 diff = 0; u32 n = 0, big = 0;
    for (u32 y = 10; y < kH - 10; ++y) for (u32 x = 10; x < kW - 10; ++x) {
        if (x > kW / 2 - 12 && x < kW / 2 + 12) continue;   // o degrau
        for (u32 c = 0; c < 3; ++c) {
            const f32 d = std::fabs(flat.at(x, y)[c] - deep.at(x, y)[c]);
            diff += d; ++n; big += d > 0.1f;
        }
    }
    std::printf("    média %.5f, grandes %u de %u ", diff / n, big, n);
    AUREA_CHECK(diff / n < 0.01);
    AUREA_CHECK(big < n / 100);
}

AUREA_TEST(DepthScene3D, MovingTheCameraShowsRealParallax) {
    AUREA_REQUIRE_GPU();
    using namespace depth_scene_test;
    Scene s(kW, kH);
    const LayerId id = s.image(striped(), kW * 0.5f, kH * 0.5f);
    inject(s, id, kW, kH, [](f32 u, f32) { return u < 0.5f ? 1.0f : 0.0f; });
    auto& fx = relief(s, id, 0.0f);
    camera(s, 20.0f);
    const FloatImage flat = s.render();
    fx.params[depth_relief::kDepth].constant = ParamValue::scalar(120.0f);
    const FloatImage deep = s.render();
    u32 nr = 0, nb = 0;
    const f32 redFlat = centroid(flat, 0, &nr), blueFlat = centroid(flat, 2, &nb);
    const f32 redDeep = centroid(deep, 0), blueDeep = centroid(deep, 2);
    std::printf("    vermelho (perto) %.1f→%.1f, azul (longe) %.1f→%.1f ", redFlat, redDeep, blueFlat, blueDeep);
    AUREA_CHECK(nr > 200 && nb > 200);
    AUREA_CHECK(redDeep >= 0 && blueDeep >= 0);
    // A câmera foi para a direita: o perto anda para a esquerda, o longe para a direita.
    AUREA_CHECK(redDeep < redFlat - 2.0f);
    AUREA_CHECK(blueDeep > blueFlat + 2.0f);
    AUREA_CHECK((blueDeep - blueFlat) - (redDeep - redFlat) > 8.0f);
}

AUREA_TEST(DepthScene3D, ReliefHasRealDepthAgainstAnotherPlane) {
    AUREA_REQUIRE_GPU();
    using namespace depth_scene_test;
    Scene s(kW, kH);
    const LayerId id = s.image(striped(), kW * 0.5f, kH * 0.5f);
    inject(s, id, kW, kH, [](f32 u, f32) { return u < 0.5f ? 1.0f : 0.0f; });
    (void)relief(s, id, 400.0f);
    // Um plano verde em z = 0: o perto (z −200) passa na frente, o longe (+200) fica atrás.
    const LayerId wall = s.solid(static_cast<f32>(kW), static_cast<f32>(kH), Vec4{0, 1, 0, 1}, kW * 0.5f, kH * 0.5f);
    s.comp->layer(wall)->threeD = true;
    const FloatImage im = s.render();
    const f32* left = im.at(30, kH / 2);
    const f32* right = im.at(kW - 30, kH / 2);
    std::printf("    esquerda %.2f %.2f %.2f, direita %.2f %.2f %.2f ", left[0], left[1], left[2], right[0], right[1], right[2]);
    AUREA_CHECK(!(left[1] > 0.5f && left[0] < 0.2f));   // a foto, não o verde
    AUREA_CHECK(right[1] > 0.5f && right[0] < 0.2f);    // o verde na frente do fundo
}

AUREA_TEST(DepthScene3D, TearingOpensTheEdgeInsteadOfStretchingIt) {
    AUREA_REQUIRE_GPU();
    using namespace depth_scene_test;
    u32 holes[2]{};
    for (u32 k = 0; k < 2; ++k) {
        Scene s(kW, kH);
        s.comp->set_transparent_background(true);
        const LayerId id = s.image(striped(), kW * 0.5f, kH * 0.5f);
        inject(s, id, kW, kH, [](f32 u, f32) { return u < 0.5f ? 1.0f : 0.0f; });
        auto& fx = relief(s, id, 120.0f, k ? 100.0f : 0.0f);
        fx.params[depth_relief::kFill].constant = ParamValue::boolean(false);
        camera(s, 20.0f);
        const FloatImage im = s.render();
        for (u32 y = 20; y < kH - 20; ++y) for (u32 x = kW / 2 - 40; x < kW / 2 + 40; ++x) holes[k] += im.at(x, y)[3] < 0.5f;
    }
    std::printf("    buracos esticando %u, rasgando %u ", holes[0], holes[1]);
    AUREA_CHECK(holes[1] > holes[0] + 200);
}

namespace depth_scene_test {
constexpr u32 kV = 264;
ImagePixels room() {
    ImagePixels px = uniform_image(kV, kV, 25, 25, 25);
    for (u32 y = 30; y < 70; ++y) for (u32 x = 30; x < 70; ++x) {
        u8* p = &px.rgba[(static_cast<usize>(y) * kV + x) * 4];
        p[0] = p[1] = p[2] = 255;   // a janela
    }
    return px;
}
f32 chair(f32 u, f32 v) { return u > 100.f / kV && u < 140.f / kV && v > 100.f / kV && v < 140.f / kV ? 1.0f : 0.0f; }
EffectInstance& volume(Scene& s, LayerId id) {
    auto& fx = s.add_effect(id, effect_keys::kVolumetricLight);
    fx.params[0].constant = ParamValue::scalar(250.0f);   // intensidade
    fx.params[10].constant = ParamValue::scalar(0.0f);    // névoa
    fx.params[13].constant = ParamValue::scalar(0.0f);    // poeira
    fx.params[16].constant = ParamValue::scalar(2.0f);    // qualidade máxima
    fx.params[1].constant = ParamValue::vec2(50.0f / kV, 50.0f / kV);   // o centro da janela
    fx.params[5].constant = ParamValue::scalar(100.0f);   // feixes até a luz
    return fx;
}
f32 luma(const FloatImage& im, u32 x, u32 y) {
    const f32* p = im.at(x, y);
    return 0.2126f * p[0] + 0.7152f * p[1] + 0.0722f * p[2];
}
} // namespace depth_scene_test

AUREA_TEST(DepthScene3D, FillBehindTheEdgesClosesTheRevealedHoles) {
    AUREA_REQUIRE_GPU();
    using namespace depth_scene_test;
    u32 holes[2]{}, defaultHoles = 0;
    for (u32 k = 0; k < 2; ++k) {
        Scene s(kW, kH);
        s.comp->set_transparent_background(true);
        const LayerId id = s.image(striped(), kW * 0.5f, kH * 0.5f);
        inject(s, id, kW, kH, [](f32 u, f32) { return u < 0.5f ? 1.0f : 0.0f; });
        auto& fx = relief(s, id, 120.0f, 100.0f);
        fx.params[depth_relief::kFill].constant = ParamValue::boolean(k == 1);
        if (k == 1) {
            const FloatImage still = s.render();   // câmera padrão: nenhum buraco
            for (u32 y = 0; y < kH; ++y) for (u32 x = 0; x < kW; ++x) defaultHoles += still.at(x, y)[3] < 0.1f;   // borda serrilhada não conta
        }
        camera(s, 20.0f);
        const FloatImage im = s.render();
        for (u32 y = 20; y < kH - 20; ++y) for (u32 x = kW / 2 - 40; x < kW / 2 + 40; ++x) holes[k] += im.at(x, y)[3] < 0.5f;
    }
    std::printf("    buracos sem preencher %u, preenchendo %u, câmera padrão %u ", holes[0], holes[1], defaultHoles);
    AUREA_CHECK(holes[0] > 500);
    AUREA_CHECK(holes[1] * 10 < holes[0]);
    AUREA_CHECK_EQ(defaultHoles, 0u);
}

AUREA_TEST(DepthScene3D, VolumetricLightCastsShaftsFromTheWindow) {
    AUREA_REQUIRE_GPU();
    using namespace depth_scene_test;
    Scene s(kV, kV);
    const LayerId id = s.image(room(), kV * 0.5f, kV * 0.5f);
    inject(s, id, kV, kV, [](f32, f32) { return 0.0f; });
    const FloatImage before = s.render();
    (void)volume(s, id);
    const FloatImage after = s.render(FrameIndex{0}, 1, true);
    const f32 onAxis = luma(after, 120, 120) - luma(before, 120, 120);
    const f32 farAway = luma(after, 250, 20) - luma(before, 250, 20);
    std::printf("    feixe %.4f, fora do feixe %.4f ", onAxis, farAway);
    AUREA_CHECK(onAxis > 0.02f);
    AUREA_CHECK(onAxis > farAway * 2.0f);
}

AUREA_TEST(DepthScene3D, ObjectInFrontOfTheLightShadowsTheShaft) {
    AUREA_REQUIRE_GPU();
    using namespace depth_scene_test;
    f32 shadow[2]{}, open[2]{};
    for (u32 k = 0; k < 2; ++k) {
        Scene s(kV, kV);
        const LayerId id = s.image(room(), kV * 0.5f, kV * 0.5f);
        inject(s, id, kV, kV, chair);
        const FloatImage before = s.render();
        auto& fx = volume(s, id);
        fx.params[9].constant = ParamValue::scalar(k ? 100.0f : 0.0f);   // bloqueio pela profundidade
        const FloatImage after = s.render(FrameIndex{0}, 1, true);
        if (const char* dir = std::getenv("AUREA_DEPTH_PNG"); dir && *dir)
            (void)write_png(std::string(dir) + (k ? "/vol_bloqueio.png" : "/vol_livre.png"), after.encoded());
        shadow[k] = luma(after, 190, 190) - luma(before, 190, 190);   // atrás da cadeira
        open[k] = luma(after, 190, 70) - luma(before, 190, 70);       // feixe livre
    }
    std::printf("    atrás da cadeira %.4f→%.4f, livre %.4f→%.4f ", shadow[0], shadow[1], open[0], open[1]);
    AUREA_CHECK(shadow[1] < shadow[0] * 0.75f);
    AUREA_CHECK(open[1] > open[0] * 0.75f);
}

AUREA_TEST(DepthScene3D, FogGrowsWithDistance) {
    AUREA_REQUIRE_GPU();
    using namespace depth_scene_test;
    Scene s(kV, kV);
    // A janela (longe) e a cadeira (perto) igualmente claras na sala escura.
    ImagePixels px = room();
    for (u32 y = 100; y < 140; ++y) for (u32 x = 100; x < 140; ++x) {
        u8* q = &px.rgba[(static_cast<usize>(y) * kV + x) * 4];
        q[0] = q[1] = q[2] = 255;
    }
    const LayerId id = s.image(std::move(px), kV * 0.5f, kV * 0.5f);
    inject(s, id, kV, kV, chair);
    auto& fx = volume(s, id);
    fx.params[0].constant = ParamValue::scalar(0.0f);
    fx.params[10].constant = ParamValue::scalar(0.0f);
    fx.params[13].constant = ParamValue::scalar(0.0f);   // sem poeira
    const FloatImage clear = s.render(FrameIndex{0}, 1, true);
    s.comp->layer(id)->effects.back().params[10].constant = ParamValue::scalar(80.0f);
    const FloatImage im = s.render(FrameIndex{0}, 1, true);
    // A névoa física leva a superfície para a cor do ar: quanto mais longe,
    // mais ela muda (perto quase não muda).
    const f32 nearChange = std::fabs(luma(im, 120, 120) - luma(clear, 120, 120));
    const f32 farChange = std::fabs(luma(im, 50, 50) - luma(clear, 50, 50));
    std::printf("    perto %.4f, longe %.4f ", nearChange, farChange);
    AUREA_CHECK(farChange > nearChange * 2.0f);
    AUREA_CHECK(farChange > 0.02f);
}

AUREA_TEST(DepthScene3D, DustGlowsInTheLightAndMovesInTime) {
    AUREA_REQUIRE_GPU();
    using namespace depth_scene_test;
    Scene s(kV, kV);
    const LayerId id = s.image(room(), kV * 0.5f, kV * 0.5f);
    inject(s, id, kV, kV, [](f32, f32) { return 0.0f; });
    auto& fx = volume(s, id);
    fx.params[17].constant = ParamValue::boolean(true);   // só a luz
    const FloatImage clean = s.render(FrameIndex{0}, 1, true);
    fx.params[13].constant = ParamValue::scalar(100.0f);
    fx.params[15].constant = ParamValue::scalar(100.0f);
    const FloatImage dusty = s.render(FrameIndex{0}, 1, true);
    const FloatImage later = s.render(FrameIndex{20}, 1, true);
    f32 added = 0, moved = 0;
    for (u32 y = 70; y < 200; ++y) for (u32 x = 70; x < 200; ++x) {
        added = std::max(added, luma(dusty, x, y) - luma(clean, x, y));
        moved = std::max(moved, std::fabs(luma(dusty, x, y) - luma(later, x, y)));
    }
    std::printf("    poeira +%.4f, movimento %.4f ", added, moved);
    AUREA_CHECK(added > 0.02f);
    AUREA_CHECK(moved > 0.02f);
}

AUREA_TEST(DepthScene3D, VolumetricLightWithoutAMapStillExports) {
    AUREA_REQUIRE_GPU();
    Scene s(200, 120);
    const LayerId id = s.solid(200, 120, Vec4{0.05f, 0.05f, 0.05f, 1}, 100, 60);
    auto& fx = s.add_effect(id, effect_keys::kVolumetricLight);
    fx.params[3].constant = ParamValue::scalar(1.0f);     // ponto de luz
    const FloatImage before = s.render();
    (void)before;
    const FloatImage im = s.render(FrameIndex{0}, 1, true);
    AUREA_CHECK(!im.px.empty());
    AUREA_CHECK(im.mean().x > 0.06f);
}

// --- Luz 3D (IA): cena escura, luz pontual andando pelo relevo -------------
namespace depth_scene_test {
EffectInstance& light3d(Scene& s, LayerId id, f32 x, f32 y) {
    auto& fx = s.add_effect(id, effect_keys::kDepthLight);
    fx.params[1].constant = ParamValue::vec2(x, y);
    fx.params[15].constant = ParamValue::scalar(0.0f);   // sem halo: mede só a superfície
    return fx;
}
} // namespace depth_scene_test

AUREA_TEST(DepthScene3D, Light3DLightsWhereTheLightIs) {
    AUREA_REQUIRE_GPU();
    using namespace depth_scene_test;
    f32 left[2]{}, right[2]{};
    for (u32 k = 0; k < 2; ++k) {
        Scene s(kV, kV);
        const LayerId id = s.image(uniform_image(kV, kV, 160, 160, 160), kV * 0.5f, kV * 0.5f);
        inject(s, id, kV, kV, [](f32, f32) { return 0.5f; });
        (void)light3d(s, id, k ? 0.8f : 0.2f, 0.5f);
        const FloatImage im = s.render(FrameIndex{0}, 1, true);
        left[k] = luma(im, kV / 5, kV / 2);
        right[k] = luma(im, kV * 4 / 5, kV / 2);
    }
    std::printf("    luz à esquerda %.3f|%.3f, à direita %.3f|%.3f ", left[0], right[0], left[1], right[1]);
    AUREA_CHECK(left[0] > right[0] * 2.0f);
    AUREA_CHECK(right[1] > left[1] * 2.0f);
    // A cena fica escura longe da luz (o método dos tutoriais).
    AUREA_CHECK(right[0] < 0.25f);
}

AUREA_TEST(DepthScene3D, Light3DReliefCastsAShadow) {
    AUREA_REQUIRE_GPU();
    using namespace depth_scene_test;
    // Um bloco alto no meio, a luz baixa à esquerda: o chão logo à direita do
    // bloco fica na sombra só com "Sombras" ligadas.
    f32 behind[2]{}, open[2]{};
    for (u32 k = 0; k < 2; ++k) {
        Scene s(kV, kV);
        const LayerId id = s.image(uniform_image(kV, kV, 160, 160, 160), kV * 0.5f, kV * 0.5f);
        inject(s, id, kV, kV, [](f32 u, f32 v) { return u > 0.42f && u < 0.52f && v > 0.3f && v < 0.7f ? 1.0f : 0.0f; });
        auto& fx = light3d(s, id, 0.25f, 0.5f);
        fx.params[2].constant = ParamValue::scalar(30.0f);    // luz perto do chão
        fx.params[8].constant = ParamValue::scalar(100.0f);   // relevo alto
        fx.params[12].constant = ParamValue::scalar(k ? 100.0f : 0.0f);
        const FloatImage im = s.render(FrameIndex{0}, 1, true);
        if (const char* dir = std::getenv("AUREA_DEPTH_PNG"); dir && *dir)
            (void)write_png(std::string(dir) + (k ? "/luz3d_sombra.png" : "/luz3d_sem_sombra.png"), im.encoded());
        behind[k] = luma(im, static_cast<u32>(kV * 0.60f), kV / 2);
        open[k] = luma(im, static_cast<u32>(kV * 0.10f), kV / 2);       // do lado da luz, nada no caminho
    }
    std::printf("    atrás do bloco %.4f→%.4f, livre %.4f→%.4f ", behind[0], behind[1], open[0], open[1]);
    AUREA_CHECK(behind[1] < behind[0] * 0.7f);
    AUREA_CHECK(open[1] > open[0] * 0.85f);
}

AUREA_TEST(DepthScene3D, Light3DWithoutAMapStillExports) {
    AUREA_REQUIRE_GPU();
    Scene s(200, 120);
    const LayerId id = s.solid(200, 120, Vec4{0.6f, 0.6f, 0.6f, 1}, 100, 60);
    auto& fx = s.add_effect(id, effect_keys::kDepthLight);
    fx.params[1].constant = ParamValue::vec2(0.5f, 0.5f);
    const FloatImage im = s.render(FrameIndex{0}, 1, true);
    AUREA_CHECK(!im.px.empty());
    const f32 center = im.at(100, 60)[0], corner = im.at(4, 4)[0];
    std::printf("    centro %.3f, canto %.3f ", center, corner);
    AUREA_CHECK(center > corner * 2.0f);
    AUREA_CHECK(std::isfinite(center));
}
#endif
#if defined(AUREA_TEST_VULKAN)
// Só com AUREA_DEPTH_PNG: a foto das prévias com a IA de verdade, em PNG,
// para olhar o resultado (luz volumétrica e o relevo com a câmera andando).
AUREA_TEST(DepthScene3DDemo, RealPhotoWithTheRealModel) {
    AUREA_REQUIRE_GPU();
    const char* dir = std::getenv("AUREA_DEPTH_PNG");
    if (!dir || !*dir) { std::printf("(sem AUREA_DEPTH_PNG: pulado) "); return; }
    ImagePixels photo;
    if (const char* path = std::getenv("AUREA_DEMO_PHOTO"); path && *path) {
        int pw = 0, ph = 0, pc = 0;
        std::ifstream f(path, std::ios::binary);
        const std::vector<u8> bytes((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        if (u8* px = bytes.empty() ? nullptr : stbi_load_from_memory(bytes.data(), static_cast<int>(bytes.size()), &pw, &ph, &pc, 4)) {
            photo.width = static_cast<u32>(pw); photo.height = static_cast<u32>(ph);
            photo.rgba.assign(px, px + static_cast<usize>(pw) * ph * 4);
            stbi_image_free(px);
        }
    }
    if (photo.rgba.empty() && (!depth_photo(photo) || photo.rgba.empty())) return;
    const u32 w = 640, h = static_cast<u32>(640.0f * photo.height / photo.width) & ~1u;
    const f32 scale = 640.0f / static_cast<f32>(photo.width);
    {
        Scene s(w, h);
        const LayerId id = s.image(photo, w * 0.5f, h * 0.5f, scale);
        (void)write_png(std::string(dir) + "/demo_original.png", s.render().encoded());
        auto& fx = s.add_effect(id, effect_keys::kVolumetricLight);
        if (const char* lx = std::getenv("AUREA_DEMO_LIGHT"); lx && *lx) {
            f32 x = 0.15f, y = 0.05f; (void)std::sscanf(lx, "%f,%f", &x, &y);
            fx.params[1].constant = ParamValue::vec2(x, y);
        } else fx.params[1].constant = ParamValue::vec2(0.15f, 0.05f);
        (void)write_png(std::string(dir) + "/demo_luz.png", s.render(FrameIndex{0}, 1, true).encoded());
        s.add_effect(id, effect_keys::kDepthMap);
        (void)write_png(std::string(dir) + "/demo_profundidade.png", s.render(FrameIndex{0}, 1, true).encoded());
    }
    for (f32 dx : {-90.0f, 0.0f, 90.0f}) {
        Scene s(w, h);
        const LayerId id = s.image(photo, w * 0.5f, h * 0.5f, scale);
        s.comp->layer(id)->threeD = true;
        auto& fx = s.add_effect(id, effect_keys::kDepthRelief);
        fx.params[depth_relief::kDepth].constant = ParamValue::scalar(260.0f);
        depth_scene_test::camera(s, dx);
        char name[64]; std::snprintf(name, sizeof name, "/demo_relevo_%+.0f.png", dx);
        (void)write_png(std::string(dir) + name, s.render(FrameIndex{0}, 1, true).encoded());
    }
}
#endif
#if defined(AUREA_TEST_VULKAN)
// Só com AUREA_DEPTH_SEQ (pasta) + AUREA_DEMO_PHOTO: a Cena 3D montada como o
// Engine::depth_scene monta (luz antes do relevo, sujeito recortado por cima,
// câmera orbitando com ease in/out), quadro a quadro em PNG, para virar vídeo.
AUREA_TEST(DepthScene3DDemo, OrbitSequenceLikeTheTool) {
    AUREA_REQUIRE_GPU();
    const char* dir = std::getenv("AUREA_DEPTH_SEQ");
    const char* path = std::getenv("AUREA_DEMO_PHOTO");
    if (!dir || !*dir || !path || !*path) { std::printf("(sem AUREA_DEPTH_SEQ: pulado) "); return; }
    ImagePixels photo;
    {
        int pw = 0, ph = 0, pc = 0;
        std::ifstream f(path, std::ios::binary);
        const std::vector<u8> bytes((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        if (u8* px = bytes.empty() ? nullptr : stbi_load_from_memory(bytes.data(), static_cast<int>(bytes.size()), &pw, &ph, &pc, 4)) {
            photo.width = static_cast<u32>(pw); photo.height = static_cast<u32>(ph);
            photo.rgba.assign(px, px + static_cast<usize>(pw) * ph * 4);
            stbi_image_free(px);
        }
    }
    if (photo.rgba.empty()) { std::printf("(foto ilegível) "); return; }
    u32 frames = 90;
    if (const char* n = std::getenv("AUREA_DEPTH_SEQ_FRAMES"); n && *n) frames = std::clamp<u32>(static_cast<u32>(std::atoi(n)), 2u, 600u);
    const u32 w = 960, h = static_cast<u32>(960.0f * photo.height / photo.width) & ~1u;
    const f32 fit = 960.0f / static_cast<f32>(photo.width);
    // Mesmas contas do Engine::depth_scene (órbita, força e profundidade 50%).
    const auto def = scene3d::default_camera(w, h);
    const f32 eye = std::max(1.0f, -def.position.z);
    const f32 screenDepth = 0.3f * static_cast<f32>(std::max(w, h));
    const f32 focus = 0.35f, farZ = screenDepth * (1.0f - focus), nearZ = -screenDepth * focus;
    const f32 travel = 0.06f * static_cast<f32>(w);
    const f32 turn = std::atan2(travel, eye) * 57.2957795f;
    const f32 fw = static_cast<f32>(w), fh = static_cast<f32>(h);
    const f32 need = std::max(depth_relief::cover_scale(fw, fh, eye, nearZ, farZ, -travel, 0, 0, turn),
                              depth_relief::cover_scale(fw, fh, eye, nearZ, farZ, travel, 0, 0, -turn));
    const f32 scale = fit * (std::getenv("AUREA_DEPTH_SEQ_OLD")
        ? 1.0f + 2.0f * travel * std::max(farZ / (eye + farZ), -nearZ / std::max(1.0f, eye + nearZ)) / fw + 0.02f
        : std::min(need + 0.015f, 1.8f));
    std::printf("[cresce %.3f] ", scale / fit);
    const bool withLight = !std::getenv("AUREA_DEPTH_SEQ_NOLIGHT");
    // AUREA_DEPTH_SEQ_LIGHT3D: a Luz 3D (escuro + lanterna pela malha) no
    // lugar da luz volumétrica, com a luz atravessando a cena.
    const bool light3d = std::getenv("AUREA_DEPTH_SEQ_LIGHT3D") != nullptr;
    const char* lightKey = light3d ? effect_keys::kDepthLight : effect_keys::kVolumetricLight;

    Scene s(w, h);
    {
        const LayerId flat = s.image(photo, w * 0.5f, h * 0.5f, fit);
        (void)write_png(std::string(dir) + "/antes.png", s.render(FrameIndex{0}, 1, true).encoded());
        s.comp->remove_layer(flat);
    }
    const LayerId bg = s.image(photo, w * 0.5f, h * 0.5f, scale);
    s.comp->layer(bg)->threeD = true;
    const ParameterRegistry& lightParams = *gpu().effects.params(effect_type_id(lightKey));
    const ParameterRegistry& reliefParams = *gpu().effects.params(effect_type_id(effect_keys::kDepthRelief));
    const auto set = [](EffectInstance& fx, const ParameterRegistry& reg, const char* name, ParamValue v) {
        const u32 i = reg.find(name);
        if (i < fx.params.size()) fx.params[i].constant = v;
    };
    if (withLight) {
        auto& light = s.add_effect(bg, lightKey);
        if (!light3d) {
            set(light, lightParams, "dust", ParamValue::scalar(45.0f));
            set(light, lightParams, "fog", ParamValue::scalar(20.0f));
        } else if (const char* extra = std::getenv("AUREA_DEPTH_SEQ_LIGHT2"); extra && *extra) {
            set(light, lightParams, "light2", ParamValue::boolean(true));
        }
        if (light3d) set(light, lightParams, "halo_size", ParamValue::scalar(std::max(photo.width, photo.height) * 0.045f));
        Vec2 found{};
        if (const char* lx = std::getenv("AUREA_DEMO_LIGHT"); lx && *lx) {
            f32 x = 0.15f, y = 0.05f; (void)std::sscanf(lx, "%f,%f", &x, &y);
            set(light, lightParams, "light", ParamValue::vec2(x, y));
        } else if (depth_relief::find_light(photo.rgba.data(), photo.width, photo.height, found)) {
            set(light, lightParams, "light", ParamValue::vec2(found.x, found.y));
            std::printf("[luz %.2f,%.2f] ", found.x, found.y);
        }
    }
    auto& relief = s.add_effect(bg, effect_keys::kDepthRelief);
    set(relief, reliefParams, "depth", ParamValue::scalar(std::min(screenDepth / scale, depth_relief::kMaxDepth)));
    set(relief, reliefParams, "focus", ParamValue::scalar(focus * 100.0f));
    if (!std::getenv("AUREA_DEPTH_SEQ_NOSUBJECT")) {
        const LayerId subj = s.image(photo, w * 0.5f, h * 0.5f, scale);
        Layer* l = s.comp->layer(subj);
        l->threeD = true;
        l->transform.position.z -= 1.0f;
        if (withLight && !std::getenv("AUREA_DEPTH_SEQ_SUBJECT_DARK")) {
            // A mesma luz do fundo, antes do recorte (como o Engine faz).
            const EffectInstance copyOfLight = s.comp->layer(bg)->effects.front();
            EffectInstance& lit = s.add_effect(subj, lightKey);
            const u32 id = lit.id;
            lit = copyOfLight;
            lit.id = id;
        }
        (void)s.add_effect(subj, effect_keys::kBackgroundRemove);
        auto& r = s.add_effect(subj, effect_keys::kDepthRelief);
        set(r, reliefParams, "depth", ParamValue::scalar(std::min(screenDepth / scale, depth_relief::kMaxDepth)));
        set(r, reliefParams, "focus", ParamValue::scalar(focus * 100.0f));
        set(r, reliefParams, "tear", ParamValue::scalar(0.0f));
        set(r, reliefParams, "fill", ParamValue::boolean(false));
        EffectInstance& back = s.comp->layer(bg)->effects.back();   // o relevo do fundo
        set(back, reliefParams, "tear", ParamValue::scalar(0.0f));
        set(back, reliefParams, "smooth", ParamValue::scalar(55.0f));
        if (withLight && !light3d) set(s.comp->layer(bg)->effects.front(), lightParams, "rim", ParamValue::scalar(0.0f));
    }
    Layer* cam = depth_scene_test::camera(s, 0.0f);
    if (!std::getenv("AUREA_DEPTH_SEQ_NOLENS")) {
        cam->camera.dofEnabled = true;
        cam->camera.focusDistance = std::max(def.nearZ + 1.0f, eye + nearZ * 0.6f);
        cam->camera.aperture = 2.0f;
        cam->camera.blurAmount = 1.0f;
        if (const char* f = std::getenv("AUREA_DEPTH_SEQ_FSTOP"); f && *f) cam->camera.aperture = static_cast<f32>(std::atof(f));
    }
    for (u32 i = 0; i < frames; ++i) {
        const f32 t = static_cast<f32>(i) / static_cast<f32>(frames - 1);
        const f32 e = t * t * (3.0f - 2.0f * t);   // ease in/out
        cam->transform.position.x = def.position.x - travel + 2.0f * travel * e;
        cam->transform.rotation.y = turn - 2.0f * turn * e;
        if (light3d && withLight) {
            // A lanterna atravessa a cena num arco, passando na frente do sujeito.
            const f32 lx = 0.08f + 0.84f * t;
            const f32 ly = 0.42f - 0.22f * std::sin(t * 3.14159265f);
            for (u32 k = 0; k < s.comp->order().size(); ++k) {
                Layer* l = s.comp->layer(s.comp->order().at(k));
                if (!l) continue;
                for (EffectInstance& fx : l->effects)
                    if (fx.type == effect_type_id(effect_keys::kDepthLight)) {
                        set(fx, lightParams, "light", ParamValue::vec2(lx, ly));
                        set(fx, lightParams, "light_z", ParamValue::scalar(58.0f + 16.0f * std::sin(t * 3.14159265f)));
                    }
            }
        }
        char name[64]; std::snprintf(name, sizeof name, "/q_%03u.png", i);
        const FloatImage im = s.render(FrameIndex{static_cast<i64>(i)}, 1, true);
        u32 black = 0;   // pixels pretos encostados na borda do quadro
        for (u32 y = 0; y < h; ++y) for (u32 x : {0u, 1u, w - 2, w - 1}) { const f32* p = im.at(x, y); black += p[0] + p[1] + p[2] < 0.02f; }
        for (u32 x = 0; x < w; ++x) for (u32 y : {0u, 1u, h - 2, h - 1}) { const f32* p = im.at(x, y); black += p[0] + p[1] + p[2] < 0.02f; }
        if (i == 0 || i + 1 == frames) std::printf("[q%u borda preta %u] ", i, black);
        (void)write_png(std::string(dir) + name, im.encoded());
    }
    std::printf("    %u quadros %ux%u ", frames, w, h);
}
#endif
#if defined(AUREA_TEST_VULKAN)
// A órbita da Cena 3D anda de lado e gira o Y para continuar olhando o centro:
// com x = −A o giro é +atan(A/d) (o mesmo sinal que EngineDepthScene usa).
AUREA_TEST(DepthScene3D, OrbitTurnKeepsTheCenterInFrame) {
    AUREA_REQUIRE_GPU();
    using namespace depth_scene_test;
    f32 centerX[2]{};
    for (u32 k = 0; k < 2; ++k) {
        Scene s(kW, kH);
        ImagePixels px = uniform_image(kW, kH, 120, 120, 120);
        for (u32 y = kH / 2 - 8; y < kH / 2 + 8; ++y) for (u32 x = kW / 2 - 8; x < kW / 2 + 8; ++x) {
            u8* p = &px.rgba[(static_cast<usize>(y) * kW + x) * 4]; p[0] = 255; p[1] = 0; p[2] = 0;
        }
        const LayerId id = s.image(std::move(px), kW * 0.5f, kH * 0.5f);
        s.comp->layer(id)->threeD = true;
        Layer* c = camera(s, -60.0f);
        const f32 eye = -scene3d::default_camera(kW, kH).position.z;
        const f32 turn = std::atan2(60.0f, eye) * 57.2957795f;
        if (k) c->transform.rotation.y = turn;
        centerX[k] = centroid(s.render(), 0);
    }
    std::printf("    sem giro %.1f, com giro %.1f (centro %u) ", centerX[0], centerX[1], kW / 2);
    AUREA_CHECK(std::fabs(centerX[1] - kW * 0.5f) < 2.0f);
    AUREA_CHECK(std::fabs(centerX[0] - kW * 0.5f) > 6.0f);
}
#endif
