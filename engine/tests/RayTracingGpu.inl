// =============================================================================
//  1.2.0 F2 — TRAÇADO DE RAIOS (beta) no renderizador 3D, por software.
//
//  Cena de aceite na GPU do host (Vulkan): espelho de metal, parede vermelha,
//  chão claro, vidro, emissivo e um objeto FORA da tela. No modo ligado:
//   (a) o objeto fora da tela aparece no reflexo (desligado, não);
//   (b) a parede vermelha avermelha o chão perto dela (GI);
//   (c) o vidro desloca o fundo (refração pelo IOR);
//   (d) o emissivo ilumina o vizinho;
//   (e) prévia e exportação mostram o mesmo efeito;
//   (f) desligado = os mesmos bytes (ligar e desligar não deixa rastro);
//   (g) salvar e abrir com o modo ligado devolve o modo e a imagem;
//   (h) aparelho sem folga (teto 0) = o renderizador de sempre, sem erro.
//  PNGs em tests/build/rt_*.png. Incluído depois de AmbientOcclusionGpu.inl.
// =============================================================================
#include "aurea/scene3d/Shape3D.hpp"
namespace rt_test {

struct Mean { f64 r = 0, g = 0, b = 0; };

Mean mean_rgb(const Image8& img, u32 x0, u32 y0, u32 x1, u32 y1) {
    Mean m;
    u32 n = 0;
    for (u32 y = y0; y < y1 && y < img.height; ++y)
        for (u32 x = x0; x < x1 && x < img.width; ++x) {
            const u8* p = img.at(x, y);
            m.r += p[0]; m.g += p[1]; m.b += p[2];
            ++n;
        }
    if (n) { m.r /= n; m.g /= n; m.b /= n; }
    return m;
}

f64 mean_abs_diff(const Image8& a, const Image8& b, u32 x0, u32 y0, u32 x1, u32 y1) {
    f64 sum = 0;
    u32 n = 0;
    for (u32 y = y0; y < y1 && y < a.height && y < b.height; ++y)
        for (u32 x = x0; x < x1 && x < a.width && x < b.width; ++x) {
            for (u32 k = 0; k < 3; ++k) sum += std::abs(static_cast<int>(a.at(x, y)[k]) - static_cast<int>(b.at(x, y)[k]));
            ++n;
        }
    return n ? sum / (3.0 * n) : 0.0;
}

/// Cubo de forma 3D com o material escolhido (cor linear, metal, rugosidade,
/// emissão opcional) e o transform dado. Devolve a camada.
Layer* box(Scene3DRig& rig, const char* name, Vec3 pos, Vec3 scale, Vec3 rot, Vec3 color, f32 metallic, f32 roughness,
           Vec3 emissive = {}, f32 emissiveStrength = 0.0f) {
    const Result<u64> id = rig.e.add_shape3d(static_cast<u32>(scene3d::Shape3DKind::Cube), name);
    AUREA_CHECK(id.ok());
    if (!id.ok()) return nullptr;
    Layer* l = current_comp(rig.e)->layer(LayerId::unpack(*id));
    if (!l) return nullptr;
    l->transform.position = pos;
    l->transform.scale = scale;
    l->transform.rotation = rot;
    l->model.materials.clear();
    for (u32 i = 0; i < scene3d::kShape3DMaxParts; ++i) {
        MaterialOverride m;
        m.materialIndex = i;
        m.mask = 1 | 2 | 4 | 16 | 32;
        m.baseColor = Vec4{color.x, color.y, color.z, 1.0f};
        m.metallic = metallic;
        m.roughness = roughness;
        if (emissiveStrength > 0.0f) {
            m.mask |= 64 | 128 | 256 | 512;
            m.emissive = emissive;
            m.emissiveStrength = emissiveStrength;
        }
        l->model.materials.push_back(m);
    }
    return l;
}

/// Placa de vidro (glTF: KHR_materials_transmission + KHR_materials_ior),
/// quadrado de lado 1 com normal +Z, dupla face.
std::string write_glass_gltf(f32 ior) {
    const f32 pos[12] = {-0.5f, -0.5f, 0.0f, 0.5f, -0.5f, 0.0f, 0.5f, 0.5f, 0.0f, -0.5f, 0.5f, 0.0f};
    const f32 nrm[12] = {0, 0, 1, 0, 0, 1, 0, 0, 1, 0, 0, 1};
    const u16 idx[6] = {0, 1, 2, 0, 2, 3};
    std::vector<u8> bin(48 + 48 + 12);
    std::memcpy(bin.data(), pos, 48);
    std::memcpy(bin.data() + 48, nrm, 48);
    std::memcpy(bin.data() + 96, idx, 12);
    static const char* b64 = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string enc;
    for (usize i = 0; i < bin.size(); i += 3) {
        const u32 v = (static_cast<u32>(bin[i]) << 16) | (i + 1 < bin.size() ? static_cast<u32>(bin[i + 1]) << 8 : 0u)
                    | (i + 2 < bin.size() ? bin[i + 2] : 0u);
        enc += b64[(v >> 18) & 63];
        enc += b64[(v >> 12) & 63];
        enc += i + 1 < bin.size() ? b64[(v >> 6) & 63] : '=';
        enc += i + 2 < bin.size() ? b64[v & 63] : '=';
    }
    char json[4096];
    std::snprintf(json, sizeof(json),
        R"({"asset":{"version":"2.0"},"scene":0,"scenes":[{"nodes":[0]}],"nodes":[{"mesh":0}],)"
        R"("extensionsUsed":["KHR_materials_transmission","KHR_materials_ior"],)"
        R"("meshes":[{"primitives":[{"attributes":{"POSITION":0,"NORMAL":1},"indices":2,"material":0}]}],)"
        R"("materials":[{"doubleSided":true,"pbrMetallicRoughness":{"baseColorFactor":[0.95,0.97,1,1],"metallicFactor":0,"roughnessFactor":0.02},)"
        R"("extensions":{"KHR_materials_transmission":{"transmissionFactor":1},"KHR_materials_ior":{"ior":%f}}}],)"
        R"("buffers":[{"byteLength":%u,"uri":"data:application/octet-stream;base64,%s"}],)"
        R"("bufferViews":[{"buffer":0,"byteOffset":0,"byteLength":48},{"buffer":0,"byteOffset":48,"byteLength":48},)"
        R"({"buffer":0,"byteOffset":96,"byteLength":12}],)"
        R"("accessors":[{"bufferView":0,"componentType":5126,"count":4,"type":"VEC3","min":[-0.5,-0.5,0],"max":[0.5,0.5,0]},)"
        R"({"bufferView":1,"componentType":5126,"count":4,"type":"VEC3"},)"
        R"({"bufferView":2,"componentType":5123,"count":6,"type":"SCALAR"}]})",
        ior, static_cast<unsigned>(bin.size()), enc.c_str());
    const std::string path = std::string("aurea_teste_vidro_") + (ior > 1.2f ? "ior15" : "ior10") + ".gltf";
    std::FILE* f = std::fopen(path.c_str(), "wb");
    if (f) {
        std::fwrite(json, 1, std::strlen(json), f);
        std::fclose(f);
    }
    return path;
}

void set_rt(Scene3DRig& rig, u32 mode, f32 gi = 1.0f) {
    AUREA_CHECK(rig.e.set_scene3d_raytracing(mode, gi));
    seek_frame(rig.e, 0);
}

Image8 shot(Scene3DRig& rig, const char* name, bool preview = false) {
    Image8 img = rig.capture(320, preview);
    (void)write_png(std::string("tests/build/rt_") + name + ".png", img);
    return img;
}

/// (a): espelho girado 45° no centro e cubos verdes FORA da tela dos dois lados.
void mirror_scene(Scene3DRig& rig) {
    AUREA_CHECK(rig.e.set_scene3d_tonemap(0, 1.f));
    (void)rig.e.add_light(0);
    box(rig, "Espelho", Vec3{160, 90, 150}, Vec3{1.3f, 1.3f, 0.06f}, Vec3{0, 45, 0}, Vec3{0.95f, 0.95f, 0.95f}, 1.0f, 0.04f);
    for (const f32 x : {-260.0f, 580.0f})
        box(rig, "Verde fora da tela", Vec3{x, 90, 150}, Vec3{1.4f, 1.4f, 1.4f}, Vec3{0, 0, 0}, Vec3{0.1f, 0.9f, 0.1f}, 0.0f, 0.6f,
            Vec3{0.1f, 1.0f, 0.1f}, 2.0f);
    seek_frame(rig.e, 0);
}

} // namespace rt_test

// (a) + (e) + (f): o objeto fora da tela no reflexo; prévia = exportação; desligar = bytes de antes.
AUREA_TEST(Scene3DRayTracingGpu, OffscreenObjectAppearsInTheMirrorOnlyWithRayTracing) {
    AUREA_REQUIRE_GPU();
    using namespace rt_test;
    Scene3DRig rig(320, 180);
    mirror_scene(rig);
    const Image8 off = shot(rig, "espelho_off");
    auto& sr = rig.e.renderer().scene_renderer();
    AUREA_CHECK(sr.stats().rayTracingProbe == 0);
    set_rt(rig, 2);
    const Image8 on = shot(rig, "espelho_alto");
    const u32 probe = sr.stats().rayTracingProbe;
    const Image8 onPreview = shot(rig, "espelho_alto_previa", true);
    set_rt(rig, 1);
    const Image8 medium = shot(rig, "espelho_medio");
    const u32 probeMedium = sr.stats().rayTracingProbe;
    set_rt(rig, 0);
    const Image8 offAgain = shot(rig, "espelho_off_de_novo");
    AUREA_CHECK(off.width == 320 && on.width == 320 && offAgain.width == 320 && medium.width == 320);
    if (off.width != 320 || on.width != 320 || offAgain.width != 320 || medium.width != 320) return;
    // O meio do espelho.
    const Mean mOff = mean_rgb(off, 150, 80, 170, 100), mOn = mean_rgb(on, 150, 80, 170, 100);
    const Mean mMed = mean_rgb(medium, 150, 80, 170, 100), mPrev = mean_rgb(onPreview, 150, 80, 170, 100);
    std::printf("\n    espelho (G-R): desligado %.1f | alto %.1f (sonda %u) | medio %.1f (sonda %u) | previa alto %.1f",
                mOff.g - mOff.r, mOn.g - mOn.r, probe, mMed.g - mMed.r, probeMedium, mPrev.g - mPrev.r);
    AUREA_CHECK(probe == 256 && probeMedium == 128);
    AUREA_CHECK_MSG((mOn.g - mOn.r) > (mOff.g - mOff.r) + 25.0, "o cubo verde fora da tela aparece no espelho com o tracado");
    AUREA_CHECK_MSG((mMed.g - mMed.r) > (mOff.g - mOff.r) + 25.0, "tambem no Medio");
    // (e) A prévia mostra o mesmo reflexo que a exportação.
    AUREA_CHECK_MSG(std::fabs((mPrev.g - mPrev.r) - (mOn.g - mOn.r)) < 12.0, "previa e exportacao com o mesmo reflexo");
    // (f) Ligar e desligar não deixa rastro: os mesmos bytes do desligado.
    AUREA_CHECK(off.rgba == offAgain.rgba);
}

// (b) GI: a parede vermelha (ao fundo) avermelha o chão perto dela; longe dela,
// bem menos. Força 0 do GI = sem o rebatimento.
AUREA_TEST(Scene3DRayTracingGpu, RedWallTintsTheFloorWithBouncedLight) {
    AUREA_REQUIRE_GPU();
    using namespace rt_test;
    Scene3DRig rig(320, 180);
    AUREA_CHECK(rig.e.set_scene3d_tonemap(0, 1.f));
    (void)rig.e.add_light(0);
    box(rig, "Chao", Vec3{160, 160, 150}, Vec3{4.0f, 0.1f, 3.5f}, Vec3{}, Vec3{0.8f, 0.8f, 0.8f}, 0.0f, 0.9f);
    box(rig, "Parede", Vec3{160, 110, 300}, Vec3{3.5f, 1.2f, 0.1f}, Vec3{}, Vec3{0.85f, 0.03f, 0.03f}, 0.0f, 0.9f);
    seek_frame(rig.e, 0);
    const Image8 off = shot(rig, "parede_off");
    set_rt(rig, 2);
    const Image8 on = shot(rig, "parede_alto");
    set_rt(rig, 2, 0.0f);
    const Image8 noGi = shot(rig, "parede_alto_gi0");
    AUREA_CHECK(off.width == 320 && on.width == 320 && noGi.width == 320);
    if (off.width != 320 || on.width != 320 || noGi.width != 320) return;
    // O chão logo na frente da base da parede, e o chão perto da câmera.
    const Mean nOff = mean_rgb(off, 130, 119, 190, 124), nOn = mean_rgb(on, 130, 119, 190, 124);
    const Mean nNoGi = mean_rgb(noGi, 130, 119, 190, 124);
    const Mean fOff = mean_rgb(off, 130, 142, 190, 150), fOn = mean_rgb(on, 130, 142, 190, 150);
    const f64 nearGain = (nOn.r - nOn.g) - (nOff.r - nOff.g), farGain = (fOn.r - fOn.g) - (fOff.r - fOff.g);
    std::printf("\n    chao perto da parede (R-G): desligado %.1f | tracado %.1f | GI 0 %.1f; ganho perto %.1f, longe %.1f",
                nOff.r - nOff.g, nOn.r - nOn.g, nNoGi.r - nNoGi.g, nearGain, farGain);
    AUREA_CHECK_MSG(nearGain > 4.0, "a parede vermelha tinge o chao com o tracado");
    AUREA_CHECK_MSG(nearGain > farGain + 2.0, "mais perto da parede, mais vermelho");
    AUREA_CHECK_MSG((nOn.r - nOn.g) > (nNoGi.r - nNoGi.g) + 4.0, "a forca do GI controla o rebatimento");
}

// (c) Refração: com o traçado o IOR do vidro desloca o fundo; sem, quase nada muda.
AUREA_TEST(Scene3DRayTracingGpu, GlassRefractsTheBackgroundByItsIor) {
    AUREA_REQUIRE_GPU();
    using namespace rt_test;
    auto render = [](f32 ior, u32 mode) {
        Scene3DRig rig(320, 180);
        AUREA_CHECK(rig.e.set_scene3d_tonemap(0, 1.f));
        (void)rig.e.add_light(0);
        // Fundo: vermelho à esquerda, azul à direita.
        box(rig, "Vermelho", Vec3{110, 90, 380}, Vec3{1.2f, 2.2f, 0.3f}, Vec3{}, Vec3{0.9f, 0.05f, 0.05f}, 0.0f, 0.7f,
            Vec3{0.9f, 0.05f, 0.05f}, 0.5f);
        box(rig, "Azul", Vec3{210, 90, 380}, Vec3{1.2f, 2.2f, 0.3f}, Vec3{}, Vec3{0.05f, 0.1f, 0.9f}, 0.0f, 0.7f,
            Vec3{0.05f, 0.1f, 0.9f}, 0.5f);
        ModelImport mi;
        mi.path = write_glass_gltf(ior);
        const auto glass = rig.e.import_model(mi);
        AUREA_CHECK(glass.ok());
        if (glass.ok()) {
            Layer* g = current_comp(rig.e)->layer(LayerId::unpack(*glass));
            if (g) {
                g->transform.position = Vec3{160, 90, 120};
                g->transform.rotation = Vec3{0, 40, 0};
            }
        }
        if (mode) AUREA_CHECK(rig.e.set_scene3d_raytracing(mode, 1.0f));
        seek_frame(rig.e, 0);
        char name[64];
        std::snprintf(name, sizeof(name), "vidro_ior%s_%s", ior > 1.2f ? "15" : "10", mode ? "alto" : "off");
        return shot(rig, name);
    };
    const Image8 off10 = render(1.0f, 0), off15 = render(1.5f, 0), on10 = render(1.0f, 2), on15 = render(1.5f, 2);
    AUREA_CHECK(off10.width == 320 && off15.width == 320 && on10.width == 320 && on15.width == 320);
    if (off10.width != 320 || off15.width != 320 || on10.width != 320 || on15.width != 320) return;
    // A faixa do vidro em volta da divisa vermelho/azul.
    const f64 dOff = mean_abs_diff(off10, off15, 135, 60, 185, 120), dOn = mean_abs_diff(on10, on15, 135, 60, 185, 120);
    std::printf("\n    vidro, diferenca IOR 1,0 x 1,5: desligado %.2f | tracado %.2f", dOff, dOn);
    AUREA_CHECK_MSG(dOn > dOff + 3.0, "com o tracado o IOR desvia o fundo visto pelo vidro");
}

// (d) O emissivo ilumina o chão em volta.
AUREA_TEST(Scene3DRayTracingGpu, EmissiveObjectLightsItsNeighbour) {
    AUREA_REQUIRE_GPU();
    using namespace rt_test;
    Scene3DRig rig(320, 180);
    AUREA_CHECK(rig.e.set_scene3d_tonemap(0, 1.f));
    box(rig, "Chao", Vec3{160, 160, 150}, Vec3{4.0f, 0.1f, 3.5f}, Vec3{}, Vec3{0.8f, 0.8f, 0.8f}, 0.0f, 0.9f);
    box(rig, "Lampada", Vec3{160, 135, 150}, Vec3{0.5f, 0.5f, 0.5f}, Vec3{}, Vec3{1.0f, 0.5f, 0.1f}, 0.0f, 0.5f,
        Vec3{1.0f, 0.45f, 0.08f}, 6.0f);
    seek_frame(rig.e, 0);
    const Image8 off = shot(rig, "emissivo_off");
    set_rt(rig, 2);
    const Image8 on = shot(rig, "emissivo_alto");
    AUREA_CHECK(off.width == 320 && on.width == 320);
    if (off.width != 320 || on.width != 320) return;
    // O chão à direita e à esquerda da lâmpada.
    const Mean lOff = mean_rgb(off, 185, 128, 205, 138), lOn = mean_rgb(on, 185, 128, 205, 138);
    const Mean rOff = mean_rgb(off, 115, 128, 135, 138), rOn = mean_rgb(on, 115, 128, 135, 138);
    std::printf("\n    chao perto do emissivo (R-B): desligado %.1f / %.1f | tracado %.1f / %.1f",
                lOff.r - lOff.b, rOff.r - rOff.b, lOn.r - lOn.b, rOn.r - rOn.b);
    AUREA_CHECK_MSG((lOn.r - lOn.b) > (lOff.r - lOff.b) + 4.0, "o emissivo laranja ilumina o chao a direita");
    AUREA_CHECK_MSG((rOn.r - rOn.b) > (rOff.r - rOff.b) + 4.0, "e a esquerda");
}

// (g) + (h): gravar e abrir com o traçado ligado; aparelho que não pode = o de sempre.
AUREA_TEST(Scene3DRayTracingGpu, SaveOpenKeepsTheModeAndCapZeroFallsBackWithoutError) {
    AUREA_REQUIRE_GPU();
    using namespace rt_test;
    Scene3DRig rig(320, 180);
    mirror_scene(rig);
    const Image8 off = shot(rig, "fallback_off");
    // Regra no motor: modo preso em 0..2, força em 0..2, um passo de desfazer.
    AUREA_CHECK(rig.e.set_scene3d_raytracing(7, 9.0f));
    f32 q[2]{};
    AUREA_CHECK(rig.e.query_scene3d_raytracing(q) && q[0] == 2.0f && q[1] == 2.0f);
    AUREA_CHECK(rig.e.set_scene3d_raytracing(2, 1.5f));
    seek_frame(rig.e, 0);
    const Image8 on = shot(rig, "gravar_antes");
    const std::string path = std::string(std::getenv("TEMP") ? std::getenv("TEMP") : ".") + "/aurea_teste_tracado.aurea";
    AUREA_CHECK(rig.e.save_project(path.c_str()).ok());
    AUREA_CHECK(rig.e.load_project(path.c_str()).ok());
    seek_frame(rig.e, 0);
    f32 r[2]{};
    AUREA_CHECK(rig.e.query_scene3d_raytracing(r) && r[0] == 2.0f && std::fabs(r[1] - 1.5f) < 1e-6f);
    const Image8 reopened = shot(rig, "gravar_depois");
    AUREA_CHECK(on.width == 320 && reopened.width == 320);
    if (on.width == 320 && reopened.width == 320) {
        const f64 d = mean_abs_diff(on, reopened, 0, 0, 320, 180);
        std::printf("\n    gravar/abrir com o tracado: diferenca media %.3f", d);
        AUREA_CHECK(d < 0.5);
    }
    // (h) Aparelho que não aguenta (limite 0): o MESMO projeto, com o modo
    // ligado, sai pelo renderizador de sempre — sem erro e com os bytes do
    // desligado. Limite 1 = o Médio do aparelho com pouca memória.
    auto& sr = rig.e.renderer().scene_renderer();
    AUREA_CHECK(rig.e.set_scene3d_raytracing(0, 1.5f));
    seek_frame(rig.e, 0);
    const Image8 offReopened = shot(rig, "fallback_desligado");
    AUREA_CHECK(rig.e.set_scene3d_raytracing(2, 1.5f));
    sr.set_ray_tracing_limit(0);
    seek_frame(rig.e, 0);
    const Image8 capped = shot(rig, "fallback_limite0");
    const u32 fallbacks = sr.stats().rayTracingFallbacks, cappedProbe = sr.stats().rayTracingProbe;
    sr.set_ray_tracing_limit(1);
    const Image8 lowMemory = shot(rig, "fallback_limite1");
    const u32 lowProbe = sr.stats().rayTracingProbe;
    sr.set_ray_tracing_limit(2);
    std::printf("\n    limite 0: sonda %u, quedas %u | limite 1: sonda %u", cappedProbe, fallbacks, lowProbe);
    AUREA_CHECK(cappedProbe == 0 && fallbacks > 0 && lowProbe == 128);
    AUREA_CHECK(capped.width == 320 && offReopened.width == 320 && lowMemory.width == 320);
    AUREA_CHECK_MSG(capped.rgba == offReopened.rgba, "sem o tracado no aparelho: exatamente o renderizador de sempre");
    (void)off;
}

// 1.2.4 item 7 (Discord): "reflexos reais com linhas, baixa qualidade e
// borrão". Chão de metal liso (espelho e polido) GRANDE, com cubos em pé e um
// pilar, câmera pouco acima do chão. Sem os reflexos de tela (SSR desligado:
// qualidade baixa, fora da tela, superfície áspera) o reflexo é só o traçado.
// Antes: o reflexo dos cubos no chão não aparecia (a marcha começava a 1% da
// caixa - num chão grande, já dentro do cubo - e os passos pulavam o cubo), as
// faces dos cubos tinham faixas (acerto e erro alternados no chão visto de
// lado), o Médio e o Alto davam chãos de brilho diferente (o céu da sonda saía
// de um nível borrado do especular) e, com o SSR, o reflexo dobrava (linha
// onde um acabava e o outro seguia). PNGs em tests/build/rt_e_*.png.
namespace rt_test {
void mirror_floor_scene(Scene3DRig& rig, f32 floorRoughness) {
    AUREA_CHECK(rig.e.set_scene3d_tonemap(0, 1.f));
    AUREA_CHECK(rig.e.set_studio_environment(1).ok());
    (void)rig.e.add_light(0);
    box(rig, "Chao espelho", Vec3{320, 300, 500}, Vec3{14.0f, 0.2f, 12.0f}, Vec3{}, Vec3{0.92f, 0.92f, 0.92f}, 1.0f, floorRoughness);
    box(rig, "Vermelho", Vec3{200, 240, 420}, Vec3{1.0f, 1.0f, 1.0f}, Vec3{0, 30, 0}, Vec3{0.85f, 0.06f, 0.05f}, 0.0f, 0.5f);
    box(rig, "Pilar", Vec3{330, 200, 450}, Vec3{0.25f, 1.8f, 0.25f}, Vec3{}, Vec3{0.9f, 0.9f, 0.9f}, 0.0f, 0.4f);
    box(rig, "Azul", Vec3{450, 230, 560}, Vec3{1.2f, 1.2f, 1.2f}, Vec3{0, -20, 0}, Vec3{0.05f, 0.15f, 0.85f}, 0.0f, 0.5f);
    seek_frame(rig.e, 0);
}

/// Média dos saltos de luminância entre linhas vizinhas que fogem da rampa
/// (|segunda diferença| acima de 6 níveis), numa caixa: as LINHAS.
f64 band_score(const Image8& img, u32 x0, u32 y0, u32 x1, u32 y1) {
    auto luma = [&](u32 x, u32 y) {
        const u8* p = img.at(x, y);
        return 0.2126 * p[0] + 0.7152 * p[1] + 0.0722 * p[2];
    };
    f64 sum = 0;
    u32 n = 0;
    for (u32 x = x0; x < x1 && x < img.width; ++x)
        for (u32 y = y0 + 1; y + 1 < y1 && y + 1 < img.height; ++y) {
            const f64 d2 = std::fabs(luma(x, y - 1) - 2.0 * luma(x, y) + luma(x, y + 1));
            if (d2 > 6.0) sum += d2;
            ++n;
        }
    return n ? sum / n : 0.0;
}
} // namespace rt_test

AUREA_TEST(Scene3DRayTracingGpu, MirrorFloorReflectionHasNoBandsAndStaysSharp) {
    AUREA_REQUIRE_GPU();
    using namespace rt_test;
    for (const f32 rough : {0.03f, 0.25f}) {
        Scene3DRig rig(640, 360);
        mirror_floor_scene(rig, rough);
        auto& sr = rig.e.renderer().scene_renderer();
        const char* tag = rough < 0.1f ? "espelho" : "polido";
        auto save = [&](const Image8& img, const char* what) {
            char name[96];
            std::snprintf(name, sizeof(name), "tests/build/rt_e_%s_%s.png", tag, what);
            (void)write_png(name, img);
        };
        // Referência: sem traçado, com o SSR (o reflexo exato do que está na tela).
        sr.set_screen_reflections(true);
        set_rt(rig, 0);
        const Image8 ref = rig.capture(640);
        save(ref, "off");
        sr.set_screen_reflections(false);
        const Image8 offNoSsr = rig.capture(640);
        save(offNoSsr, "off_semssr");
        AUREA_CHECK(ref.width == 640 && offNoSsr.width == 640);
        if (ref.width != 640 || offNoSsr.width != 640) return;
        const Mean refRed = mean_rgb(ref, 215, 250, 290, 295), refBlue = mean_rgb(ref, 350, 245, 430, 290);
        const f64 offBands = band_score(offNoSsr, 200, 160, 440, 285);
        f64 floorLuma[2]{};
        for (const u32 mode : {1u, 2u}) {
            const char* tier = mode == 1 ? "medio" : "alto";
            set_rt(rig, mode);
            // Só o traçado (sem SSR).
            const Image8 rt = rig.capture(640);
            char what[48];
            std::snprintf(what, sizeof(what), "%s_semssr", tier);
            save(rt, what);
            // Traçado + SSR (o que a prévia mostra nos aparelhos com SSR).
            sr.set_screen_reflections(true);
            const Image8 both = rig.capture(640);
            save(both, tier);
            sr.set_screen_reflections(false);
            AUREA_CHECK(rt.width == 640 && both.width == 640);
            if (rt.width != 640 || both.width != 640) continue;
            // (1) O reflexo dos cubos no chão sai do traçado (antes: nada).
            const Mean red = mean_rgb(rt, 215, 250, 290, 295), blue = mean_rgb(rt, 350, 245, 430, 290);
            // (2) Sem faixas nas faces dos cubos nem no reflexo.
            const f64 bands = band_score(rt, 200, 160, 440, 285);
            const Mean floor = mean_rgb(rt, 20, 300, 150, 355);
            floorLuma[mode - 1] = (floor.r + floor.g + floor.b) / 3.0;
            std::printf("\n    %s %s: reflexo so tracado R-G %.1f / B-R %.1f (SSR %.1f / %.1f) | linhas %.2f (desligado %.2f) | chao %.1f",
                        tag, tier, red.r - red.g, blue.b - blue.r, refRed.r - refRed.g, refBlue.b - refBlue.r, bands, offBands,
                        floorLuma[mode - 1]);
            AUREA_CHECK_MSG(red.r - red.g > 0.6 * (refRed.r - refRed.g), "o cubo vermelho aparece no chao pelo tracado");
            AUREA_CHECK_MSG(blue.b - blue.r > 0.6 * (refBlue.b - refBlue.r), "o cubo azul aparece no chao pelo tracado");
            AUREA_CHECK_MSG(bands < offBands * 1.1 + 0.05, "sem faixas a mais que o render sem tracado");
            // (3) Espelho com o SSR junto: o reflexo de tela substitui o traçado (sem
            // dobrar). No polido o chão em volta muda (o céu da sonda), não compara.
            const Mean redBoth = mean_rgb(both, 215, 250, 290, 295);
            if (rough < 0.1f)
                AUREA_CHECK_MSG(std::fabs((redBoth.r - redBoth.g) - (refRed.r - refRed.g)) < 30.0, "SSR + tracado = o reflexo de tela");
        }
        // (4) Espelho: Médio e Alto com o mesmo chão (antes: céu da sonda borrado só no Médio).
        if (rough < 0.1f) AUREA_CHECK_MSG(std::fabs(floorLuma[0] - floorLuma[1]) < 20.0, "Medio e Alto com o mesmo chao espelhado");
        sr.set_screen_reflections(true);
    }
}

// 1.2.6 (Discord, "render 3D diferente do preview"): o reflexo, a luz e o chão
// da prévia têm de sair no vídeo, também com motion blur e com pouca memória.
AUREA_TEST(Scene3DRayTracingGpu, ExportKeepsTheReflectionsAndLightOfThePreview) {
    AUREA_REQUIRE_GPU();
    using namespace rt_test;
    for (const u32 floorMode : {1u, 2u}) for (const u32 mode : {0u, 2u}) for (const bool blur : {false, true}) {
        Scene3DRig rig(320, 180);
        AUREA_CHECK(rig.e.set_scene3d_tonemap(0, 1.f));
        (void)rig.e.add_light(0);
        Layer* red = box(rig, "Vermelho", Vec3{110, 90, 60}, Vec3{0.8f, 0.8f, 0.8f}, Vec3{0, 30, 0}, Vec3{0.9f, 0.05f, 0.05f}, 0.0f, 0.4f);
        box(rig, "Espelho", Vec3{215, 90, 120}, Vec3{0.8f, 0.8f, 0.8f}, Vec3{0, 45, 0}, Vec3{0.95f, 0.95f, 0.95f}, 1.0f, 0.05f);
        AUREA_CHECK(rig.e.set_scene_floor(floorMode, 0.5f, 0.5f, 0.5f, 0.05f, 0.9f));
        if (blur && red) {
            current_comp(rig.e)->motion_blur().enabled = true;
            red->motionBlur = true;
            Track& x = red->tracks.get_or_create(TrackProperty::PositionX);
            x.set(FrameIndex{0}, 110.0f);
            x.set(FrameIndex{10}, 160.0f);
        }
        set_rt(rig, mode);
        const std::string name = "igual_c" + std::to_string(floorMode) + "_r" + std::to_string(mode) + (blur ? "_mb" : "");
        const Image8 preview = shot(rig, (name + "_previa").c_str(), true);
        const Image8 video = shot(rig, (name + "_video").c_str());
        AUREA_CHECK(rig.e.renderer().reduce_export_scene_memory());
        const Image8 lean = shot(rig, (name + "_video_pouca_memoria").c_str());
        const u32 probe = rig.e.renderer().scene_renderer().stats().rayTracingProbe;
        const auto distance = [](const Image8& a, const Image8& b) {
            f64 sum = 0;
            const usize n = std::min(a.rgba.size(), b.rgba.size());
            for (usize i = 0; i < n; ++i) sum += std::abs(static_cast<int>(a.rgba[i]) - static_cast<int>(b.rgba[i]));
            return n ? sum / static_cast<f64>(n) : 255.0;
        };
        const f64 same = distance(preview, video), reduced = distance(preview, lean);
        std::printf("\n    chao %u, tracado %u%s: previa x video %.2f, com pouca memoria %.2f (sonda %u)", floorMode, mode,
                    blur ? ", motion blur" : "", same, reduced, probe);
        AUREA_CHECK_MSG(same < 3.0, "o video tem de sair como a previa");
        AUREA_CHECK_MSG(reduced < 5.0, "pouca memoria muda a nitidez, nao o reflexo nem a luz");
        AUREA_CHECK_MSG(probe == (mode ? 128u : 0u), "o tracado desce para o Medio, nao desliga");
    }
}
