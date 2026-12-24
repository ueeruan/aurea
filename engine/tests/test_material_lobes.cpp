// Material avançado (scene3d/MaterialLobes.hpp): extensões KHR lidas do arquivo,
// material sem superfície declarada, biblioteca no todo e por parte, keyframes,
// ida e volta pelo projeto (v88), projeto sem nada disso grava como antes, e os
// shaders novos traduzem para GLES e Metal. GPU: cada material da biblioteca
// desenha diferente dos outros e o vidro deixa ver o fundo.
#include "TestFramework.hpp"
#include "ShaderTranslate.hpp"
#include "aurea/Engine.hpp"
#include "aurea/command/Command.hpp"
#include "aurea/project/Project.hpp"
#include "aurea/project/Serialization.hpp"
#include "aurea/render/RuntimeShaders.hpp"
#include "aurea/scene3d/Importer.hpp"
#include "aurea/scene3d/MaterialLobes.hpp"
#include "aurea/scene3d/MaterialPreview.hpp"
#include "aurea/scene3d/Shape3D.hpp"
#include "aurea/scene3d/Text3D.hpp"
#include "aurea/timeline/Composition.hpp"
#include "aurea/timeline/Layer.hpp"

#if defined(AUREA_TEST_VULKAN)
#include "ImageIO.hpp"
#include "VulkanBackend.hpp"
#endif

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

using namespace aurea;
using namespace aurea::scene3d;
namespace fs = std::filesystem;

namespace {

const char* kLobeTriangle =
    R"("buffers":[{"byteLength":60,"uri":"data:application/octet-stream;base64,AAAAAAAAAAAAAAAAAACAPwAAAAAAAAAAAAAAAAAAgD8AAAAAAAAAAAAAAAAAAIA/AAAAAAAAAAAAAIA/"}],
"bufferViews":[{"buffer":0,"byteLength":36},{"buffer":0,"byteOffset":36,"byteLength":24}],
"accessors":[{"bufferView":0,"componentType":5126,"count":3,"type":"VEC3","min":[0,0,0],"max":[1,1,0]},
             {"bufferView":1,"componentType":5126,"count":3,"type":"VEC2"}],)";

/// 0 vidro com todas as extensões de vidro; 1 carro; 2 tecido; 3 sem nada dito;
/// 4 superfície declarada; 5 escovado com filme.
std::string lobes_gltf() {
    return std::string(R"({"asset":{"version":"2.0"},"extensionsUsed":["KHR_materials_transmission","KHR_materials_volume","KHR_materials_ior",
"KHR_materials_dispersion","KHR_materials_clearcoat","KHR_materials_sheen","KHR_materials_anisotropy","KHR_materials_iridescence"],)")
        + kLobeTriangle + R"("materials":[
{"name":"vidro","pbrMetallicRoughness":{"metallicFactor":0,"roughnessFactor":0.1},"extensions":{"KHR_materials_transmission":{"transmissionFactor":0.9},
 "KHR_materials_ior":{"ior":1.7},"KHR_materials_volume":{"thicknessFactor":0.5,"attenuationDistance":1.0,"attenuationColor":[0.2,0.9,0.4]},"KHR_materials_dispersion":{"dispersion":0.5}}},
{"name":"carro","pbrMetallicRoughness":{"metallicFactor":0.4,"roughnessFactor":0.4},"extensions":{"KHR_materials_clearcoat":{"clearcoatFactor":1,"clearcoatRoughnessFactor":0.1}}},
{"name":"tecido","pbrMetallicRoughness":{"metallicFactor":0,"roughnessFactor":0.9},"extensions":{"KHR_materials_sheen":{"sheenColorFactor":[0.8,0.8,0.8],"sheenRoughnessFactor":0.6}}},
{"name":"mudo","pbrMetallicRoughness":{"baseColorFactor":[0.5,0.5,0.5,1]}},
{"name":"dito","pbrMetallicRoughness":{"metallicFactor":1,"roughnessFactor":0.3}},
{"name":"escovado","pbrMetallicRoughness":{"metallicFactor":1,"roughnessFactor":0.3},"extensions":{"KHR_materials_anisotropy":{"anisotropyStrength":0.7,"anisotropyRotation":0},
 "KHR_materials_iridescence":{"iridescenceFactor":1,"iridescenceThicknessMaximum":320}}}],
"meshes":[{"primitives":[{"attributes":{"POSITION":0,"TEXCOORD_0":1},"material":0},{"attributes":{"POSITION":0,"TEXCOORD_0":1},"material":1},
 {"attributes":{"POSITION":0,"TEXCOORD_0":1},"material":2},{"attributes":{"POSITION":0,"TEXCOORD_0":1},"material":3},
 {"attributes":{"POSITION":0,"TEXCOORD_0":1},"material":4},{"attributes":{"POSITION":0,"TEXCOORD_0":1},"material":5}]}],
"nodes":[{"mesh":0}],"scenes":[{"nodes":[0]}],"scene":0})";
}

std::string temp_path(const char* name) {
    const char* dir = std::getenv("TEMP");
    return std::string(dir ? dir : ".") + "/" + name;
}

struct LobeRig {
    Engine e;
    LobeRig() {
        EngineConfig ec;
        ec.workerCount = 1;
        ec.disableAutosave = true;
        AUREA_CHECK(e.initialize(ec).ok());
        AUREA_CHECK(e.new_project(320, 180, 30.0, nullptr).ok());
    }
    ~LobeRig() { e.shutdown(); }
    Layer* layer(u64 id) {
        return e.project()->timeline().composition(e.project()->timeline().current())->layer(LayerId::unpack(id));
    }
    bool undo() {
        Command u;
        u.type = CommandType::Undo;
        return e.apply_command(u).ok();
    }
    std::vector<f32> lobes(u64 id, u32 material = Engine::kAllMaterials) {
        std::vector<f32> v(Engine::kMaterialLobeValues, -1.0f);
        AUREA_CHECK(e.query_material_lobes(id, material, v.data(), static_cast<u32>(v.size())));
        return v;
    }
    u64 import(const char* file) {
        const std::string path = temp_path(file);
        std::ofstream(path, std::ios::binary) << lobes_gltf();
        ModelImport mi;
        mi.path = path;
        const Result<u64> id = e.import_model(mi);
        AUREA_CHECK(id.ok());
        return id.ok() ? *id : 0;
    }
};

constexpr u32 at(MaterialLobe l) { return lobe_index(l); }
constexpr u32 param(MaterialLobe l) { return static_cast<u32>(l); }

} // namespace

AUREA_TEST(MaterialLobes, KhrExtensionsReachTheMaterial) {
    const std::string json = lobes_gltf();
    ImportOptions o;
    const ImportResult r = import_gltf_memory(reinterpret_cast<const u8*>(json.data()), json.size(), "", o);
    AUREA_CHECK_MSG(r.ok(), r.detail.c_str());
    if (!r.ok() || r.asset->materials.size() < 6) return;
    const auto& m = r.asset->materials;
    const auto has = [](const Material& mat, MaterialLobe l) { return (mat.fileLobeMask >> at(l) & 1u) != 0; };
    AUREA_CHECK(has(m[0], MaterialLobe::Transmission) && has(m[0], MaterialLobe::Ior) && has(m[0], MaterialLobe::Thickness)
                && has(m[0], MaterialLobe::Dispersion));
    AUREA_CHECK_NEAR(m[0].fileLobes[at(MaterialLobe::Transmission)], 0.9f, 1e-5f);
    AUREA_CHECK_NEAR(m[0].fileLobes[at(MaterialLobe::Ior)], 1.7f, 1e-5f);
    AUREA_CHECK_NEAR(m[0].fileLobes[at(MaterialLobe::Dispersion)], 0.5f, 1e-5f);
    const f32 thickness = m[0].fileLobes[at(MaterialLobe::Thickness)];
    AUREA_CHECK(thickness > 0.0f && thickness <= 1.0f);
    AUREA_CHECK_NEAR(m[1].fileLobes[at(MaterialLobe::Clearcoat)], 1.0f, 1e-5f);
    AUREA_CHECK_NEAR(m[1].fileLobes[at(MaterialLobe::ClearcoatRoughness)], 0.1f, 1e-5f);
    AUREA_CHECK_NEAR(m[2].fileLobes[at(MaterialLobe::Sheen)], 0.8f, 1e-2f);
    AUREA_CHECK_NEAR(m[2].fileLobes[at(MaterialLobe::SheenRoughness)], 0.6f, 1e-5f);
    AUREA_CHECK_NEAR(m[5].fileLobes[at(MaterialLobe::Anisotropy)], 0.7f, 1e-5f);
    AUREA_CHECK_NEAR(m[5].fileLobes[at(MaterialLobe::Iridescence)], 1.0f, 1e-5f);
    AUREA_CHECK_NEAR(m[5].fileLobes[at(MaterialLobe::FilmThickness)], 320.0f, 1e-2f);
    // Só quem não disse nada ganha a superfície plausível.
    AUREA_CHECK(m[3].undeclaredSurface);
    AUREA_CHECK(!m[4].undeclaredSurface && !m[0].undeclaredSurface && !m[5].undeclaredSurface);
    // Nada disso é "ignorado": sem mapas, não há aviso.
    for (const std::string& w : r.asset->warnings) AUREA_CHECK_MSG(w.find("KHR_materials_") == std::string::npos, w.c_str());
}

AUREA_TEST(MaterialLobes, ImportedModelShowsTheFileAndOldLayersKeepTheirLook) {
    LobeRig r;
    const u64 id = r.import("aurea_teste_lobulos.gltf");
    if (!id) return;
    AUREA_CHECK(r.layer(id)->model.fileLobes);
    AUREA_CHECK_NEAR(r.lobes(id, 0)[at(MaterialLobe::Transmission)], 0.9f, 1e-5f);
    AUREA_CHECK_NEAR(r.lobes(id, 1)[at(MaterialLobe::Clearcoat)], 1.0f, 1e-5f);
    std::vector<f32> mats(6 * 8);
    AUREA_CHECK_EQ(r.e.query_materials(id, mats.data(), 6), 6u);
    AUREA_CHECK_NEAR(mats[3 * 8 + 6], 0.0f, 1e-5f);
    AUREA_CHECK_NEAR(mats[3 * 8 + 7], 0.6f, 1e-5f);
    AUREA_CHECK_NEAR(mats[4 * 8 + 6], 1.0f, 1e-5f);
    AUREA_CHECK_EQ(r.e.model_material_preset(id), 0);
    // Camada de projeto antigo: o arquivo não gravou `fileLobes`, então nada muda nela.
    r.layer(id)->model.fileLobes = false;
    AUREA_CHECK_NEAR(r.lobes(id, 0)[at(MaterialLobe::Transmission)], 0.9f, 1e-5f);   // esta já era lida
    AUREA_CHECK_EQ(r.lobes(id, 0)[at(MaterialLobe::Dispersion)], 0.0f);
    AUREA_CHECK_EQ(r.lobes(id, 2)[at(MaterialLobe::Sheen)], 0.0f);
    AUREA_CHECK_EQ(r.e.query_materials(id, mats.data(), 6), 6u);
    AUREA_CHECK_NEAR(mats[3 * 8 + 6], 1.0f, 1e-5f);
    AUREA_CHECK_NEAR(mats[3 * 8 + 7], 1.0f, 1e-5f);
    std::remove(temp_path("aurea_teste_lobulos.gltf").c_str());
}

AUREA_TEST(MaterialLobes, LibraryOnOnePartIsOneUndoStep) {
    LobeRig r;
    const u64 id = r.import("aurea_teste_lobulos_parte.gltf");
    if (!id) return;
    const u32 wood = Engine::kModelMaterialPresets - static_cast<u32>(kMaterialLibrary.size()) + 10;
    AUREA_CHECK(r.e.apply_model_material_preset(id, wood, 2));
    AUREA_CHECK_EQ(r.e.model_material_preset(id, 2), static_cast<i32>(wood));
    AUREA_CHECK_EQ(r.e.model_material_preset(id, 1), 0);
    AUREA_CHECK_EQ(r.e.model_material_preset(id), -1);
    AUREA_CHECK_EQ(r.lobes(id, 2)[2 * kMaterialLobeCount], static_cast<f32>(SurfacePattern::Wood));
    AUREA_CHECK_EQ(r.lobes(id, 1)[2 * kMaterialLobeCount], 0.0f);
    // A biblioteca não soma com o que o arquivo dizia da parte.
    AUREA_CHECK(r.e.apply_model_material_preset(id, wood, 0));
    AUREA_CHECK_EQ(r.lobes(id, 0)[at(MaterialLobe::Transmission)], 0.0f);
    AUREA_CHECK(r.undo());
    AUREA_CHECK_NEAR(r.lobes(id, 0)[at(MaterialLobe::Transmission)], 0.9f, 1e-5f);
    AUREA_CHECK_EQ(r.e.model_material_preset(id, 2), static_cast<i32>(wood));
    AUREA_CHECK(r.undo());
    AUREA_CHECK_EQ(r.e.model_material_preset(id), 0);
    AUREA_CHECK(!r.e.apply_model_material_preset(id, wood, 6));
    std::vector<f32> v(Engine::kMaterialLobeValues);
    AUREA_CHECK(!r.e.query_material_lobes(id, 6, v.data(), static_cast<u32>(v.size())));
    AUREA_CHECK(!r.e.query_material_lobes(id, 0, v.data(), static_cast<u32>(v.size()) - 1));
    std::remove(temp_path("aurea_teste_lobulos_parte.gltf").c_str());
}

AUREA_TEST(MaterialLobes, SlidersRespectTheRangeAndKeyframesAnimate) {
    LobeRig r;
    const auto shape = r.e.add_shape3d(static_cast<u32>(Shape3DKind::Sphere));
    AUREA_CHECK(shape.ok());
    if (!shape.ok()) return;
    const u64 id = *shape;
    AUREA_CHECK(!r.e.set_material_param(id, 0, param(MaterialLobe::Ior), 0.9f).ok());
    AUREA_CHECK(!r.e.set_material_param(id, 0, param(MaterialLobe::Ior), 2.6f).ok());
    AUREA_CHECK(!r.e.set_material_param(id, 0, param(MaterialLobe::Transmission), 1.1f).ok());
    AUREA_CHECK(r.e.set_material_param(id, Engine::kAllMaterials, param(MaterialLobe::Ior), 1.33f).ok());
    AUREA_CHECK(r.e.set_material_param(id, Engine::kAllMaterials, param(MaterialLobe::FilmThickness), 800.0f).ok());
    AUREA_CHECK_NEAR(r.lobes(id)[at(MaterialLobe::Ior)], 1.33f, 1e-5f);
    AUREA_CHECK_NEAR(r.lobes(id)[at(MaterialLobe::FilmThickness)], 800.0f, 1e-3f);
    // Marcar, mudar noutro quadro e ler no meio.
    const auto seek = [&](i64 f) {
        Command c;
        c.type = CommandType::PlaybackSeek;
        c.seek.time = tick_at(FrameIndex{f}, 30.0);
        AUREA_CHECK(r.e.apply_command(c).ok());
    };
    seek(0);
    AUREA_CHECK(r.e.toggle_material_keys(id, Engine::kAllMaterials, 1u << param(MaterialLobe::Wear)));
    AUREA_CHECK_EQ(r.lobes(id)[kMaterialLobeCount + at(MaterialLobe::Wear)], 2.0f);
    seek(20);
    AUREA_CHECK_EQ(r.lobes(id)[kMaterialLobeCount + at(MaterialLobe::Wear)], 1.0f);
    AUREA_CHECK(r.e.set_material_param(id, Engine::kAllMaterials, param(MaterialLobe::Wear), 1.0f).ok());
    seek(10);
    const f32 middle = r.lobes(id)[at(MaterialLobe::Wear)];
    AUREA_CHECK(middle > 0.05f && middle < 0.95f);
}

AUREA_TEST(MaterialLobes, ProjectRoundTripAndPlainProjectsKeepTheirVersion) {
    LobeRig r;
    const auto plain = r.e.add_shape3d(static_cast<u32>(Shape3DKind::Cube));
    AUREA_CHECK(plain.ok());
    std::vector<u8> bytes;
    AUREA_CHECK(ProjectSerializer::encode(*r.e.project(), SaveOptions{}, bytes).ok());
    Project before;
    LoadReport oldReport;
    AUREA_CHECK(ProjectSerializer::load_bytes(before, bytes.data(), bytes.size(), LoadOptions{}, &oldReport).ok());
    AUREA_CHECK(oldReport.timelineVersion < 88u);   // nada avançado: o arquivo é o de sempre

    const u64 id = r.import("aurea_teste_lobulos_salvar.gltf");
    if (!id) return;
    const u32 ice = Engine::kModelMaterialPresets - static_cast<u32>(kMaterialLibrary.size()) + 4;
    AUREA_CHECK(r.e.apply_model_material_preset(id, ice, 1));
    AUREA_CHECK(r.e.set_material_param(id, 1, param(MaterialLobe::Scratches), 0.4f).ok());
    AUREA_CHECK(r.e.set_scene3d_raytracing(1, 1.0f));
    const auto saved = r.lobes(id, 1);
    const std::string path = temp_path("aurea_teste_lobulos.aurea");
    AUREA_CHECK(r.e.save_project(path.c_str()).ok());
    AUREA_CHECK(r.e.load_project(path.c_str()).ok());
    AUREA_CHECK(r.layer(id) && r.layer(id)->model.fileLobes);
    AUREA_CHECK(r.lobes(id, 1) == saved);
    AUREA_CHECK_NEAR(r.lobes(id, 0)[at(MaterialLobe::Transmission)], 0.9f, 1e-5f);
    const Composition* comp = r.e.project()->timeline().composition(r.e.project()->timeline().current());
    AUREA_CHECK_EQ(comp->post_process().rayTracingVersion, kRayTracingVersion);
    std::remove(path.c_str());
    std::remove(temp_path("aurea_teste_lobulos_salvar.gltf").c_str());
}

AUREA_TEST(MaterialLobes, TextAndShapesAcceptTheChannels) {
    LobeRig r;
    Text3DSpec spec;
    spec.content = "Aurea";
    const auto text = r.e.add_text3d(spec);
    AUREA_CHECK(text.ok());
    if (!text.ok()) return;
    AUREA_CHECK(r.e.set_material_param(*text, Engine::kAllMaterials, param(MaterialLobe::Clearcoat), 0.7f).ok());
    spec.content = "Aurea 3D";
    AUREA_CHECK(r.e.set_text3d(*text, spec).ok());
    AUREA_CHECK_NEAR(r.lobes(*text)[at(MaterialLobe::Clearcoat)], 0.7f, 1e-5f);
    // Copiar e colar a camada leva o material junto.
    const u64 ids[]{*text};
    AUREA_CHECK(r.e.copy_layers(ids, 1));
    AUREA_CHECK_EQ(r.e.paste_layers(0), 1u);
    u32 found = 0;
    r.e.project()->timeline().composition(r.e.project()->timeline().current())->layers().for_each([&](LayerId lid, Layer& l) {
        if (l.kind == LayerKind::Model3D) found += std::fabs(r.lobes(lid.pack())[at(MaterialLobe::Clearcoat)] - 0.7f) < 1e-5f;
    });
    AUREA_CHECK_EQ(found, 2u);
}

namespace {

std::string lobe_source(const fs::path& path) {
    std::ifstream file(path, std::ios::binary);
    std::istringstream input(std::string((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>()));
    std::string result;
    for (std::string line; std::getline(input, line);) {
        const auto first = line.find_first_not_of(" \t");
        const auto quote = line.find('"'), end = quote == std::string::npos ? quote : line.find('"', quote + 1);
        if (first != std::string::npos && line.compare(first, 8, "#include") == 0 && end != std::string::npos) {
            // Relativo à pasta do arquivo ou, como no build, à raiz dos shaders.
            const std::string name = line.substr(quote + 1, end - quote - 1);
            fs::path next = path.parent_path() / name;
            for (fs::path up = path.parent_path(); !fs::exists(next) && up.has_relative_path(); up = up.parent_path()) next = up / name;
            result += lobe_source(next) + '\n';
        } else {
            result += line + '\n';
        }
    }
    return result;
}

} // namespace

AUREA_TEST(MaterialLobes, NewShadersTranslateToGlesAndMetal) {
    if (!runtime_shaders::compiler_available()) {
        std::printf("(runtime shader compiler unavailable) ");
        return;
    }
    const fs::path dir = fs::path(AUREA_TEST_DATA_DIR).parent_path().parent_path() / "shaders" / "scene3d";
    for (const char* file : {"pbr/pbr_adv.frag", "pbr/pbr_surface.frag", "pbr/pbr_adv_rt.frag", "pbr/pbr_surface_rt.frag",
                             "post/rt_gi.frag", "post/glass_backdrop.frag"}) {
        const std::string source = lobe_source(dir / file);
        const runtime_shaders::SourcePart parts[]{{file, source}};
        std::vector<u32> spirv;
        std::string error, essl, msl;
        const bool compiled = runtime_shaders::compile_glsl(ShaderStage::Fragment, parts, spirv, error);
        AUREA_CHECK_MSG(compiled, (std::string(file) + ": " + error).c_str());
        if (!compiled) continue;
        AUREA_CHECK_MSG(xlate::spirv_to_essl(spirv.data(), spirv.size(), essl, error), (std::string(file) + ": " + error).c_str());
        AUREA_CHECK(essl.find("#version 310 es") != std::string::npos);
        if (xlate::msl_available()) {
            u32 group[3]{};
            AUREA_CHECK_MSG(xlate::spirv_to_msl(spirv.data(), spirv.size(), "fs_main", 0xffffffffu, group, msl, error),
                            (std::string(file) + ": " + error).c_str());
            AUREA_CHECK(!msl.empty());
        }
    }
}

// O arquivo diz "emissão branca × mapa quase todo preto" (é o normal em glTF): a bola
// somava o branco inteiro e todos os visuais saíam brancos e iguais.
AUREA_TEST(MaterialLobes, BallMultipliesTheGlowByItsMap) {
    SceneAsset asset;
    Material m;
    m.baseColor = Vec4{1.0f, 0.766f, 0.336f, 1.0f};
    m.metallic = 1.0f;
    m.roughness = 0.22f;
    const std::vector<u8> dark = render_material_ball(material_ball_of(asset, m), 64);
    m.emissive = Vec3{1.0f, 1.0f, 1.0f};
    const std::vector<u8> bright = render_material_ball(material_ball_of(asset, m), 64);
    AUREA_CHECK(!dark.empty() && dark != bright);
    Image map;
    map.width = map.height = 4;
    map.rgba.assign(4u * 4u * 4u, 0);
    asset.images.push_back(map);
    m.emissiveTex.image = 0;
    AUREA_CHECK(render_material_ball(material_ball_of(asset, m), 64) == dark);
    AUREA_CHECK(material_ball_cached(material_ball_of(asset, m), 64) == dark);
    std::fill(asset.images[0].rgba.begin(), asset.images[0].rgba.end(), u8{255});
    AUREA_CHECK(material_ball_cached(material_ball_of(asset, m), 64) == bright);   // o mapa entra na chave do cache
    asset.images[0].rgba.clear();   // pixels ainda não chegaram: não acende
    AUREA_CHECK(render_material_ball(material_ball_of(asset, m), 64) == dark);

    // Visual pronto: o atlas entra pela cor média, não como decalque.
    asset.images[0].rgba.assign(4u * 4u * 4u, 255);
    for (usize i = 0; i < 4u * 4u * 4u; i += 8) asset.images[0].rgba[i] = asset.images[0].rgba[i + 1] = asset.images[0].rgba[i + 2] = 0;
    m.emissiveTex.image = -1;
    m.emissive = Vec3{};
    m.baseColorTex.image = 0;
    MaterialBall even = material_ball_of(asset, m);
    const std::vector<u8> decal = render_material_ball(even, 64);
    even.averageColor = true;
    MaterialBall plain = even;
    plain.image = nullptr;
    plain.averageColor = false;
    plain.baseColor = Vec4{0.5f, 0.383f, 0.168f, 1.0f};
    AUREA_CHECK(render_material_ball(even, 64) == render_material_ball(plain, 64));
    AUREA_CHECK(render_material_ball(even, 64) != decal);
}

#if defined(AUREA_TEST_VULKAN)
using namespace aurea::test;

// A película do aço temperado: a bola do painel e o modelo mostram a mesma cor, nos
// três níveis de luz (só o ambiente padrão, estúdio, uma lâmpada) e com traçado.
AUREA_TEST(GpuMaterialLobes, TemperedSteelMatchesItsBall) {
    Engine e;
    EngineConfig ec;
    ec.backend = new vk::Backend();
    ec.backendConfig.enableValidation = false;
    ec.disableAutosave = true;
    ec.workerCount = 2;
    AUREA_CHECK(e.initialize(ec).ok());
    const f32 black[4]{0.0f, 0.0f, 0.0f, 1.0f};
    AUREA_CHECK(e.new_project(256, 256, 30.0, nullptr, black).ok());
    const auto shape = e.add_shape3d(static_cast<u32>(Shape3DKind::Sphere));
    AUREA_CHECK(shape.ok());
    if (!shape.ok()) { e.shutdown(); return; }
    const u32 steel = Engine::kModelMaterialPresets - 1u;
    // Cor média do que não é fundo e a saturação dela.
    struct Tint { f64 r = 0, g = 0, b = 0, saturation = 0; };
    const auto tint = [](const std::vector<u8>& img) {
        Tint t;
        f64 n = 0;
        for (usize i = 0; i + 3 < img.size(); i += 4) {
            if (img[i + 3] < 128 || img[i] + img[i + 1] + img[i + 2] < 12) continue;
            t.r += img[i]; t.g += img[i + 1]; t.b += img[i + 2];
            ++n;
        }
        n = std::max(n, 1.0);
        t.r /= n; t.g /= n; t.b /= n;
        const f64 top = std::max({t.r, t.g, t.b, 1.0});
        t.saturation = (top - std::min({t.r, t.g, t.b})) / top;
        return t;
    };
    const auto text = [](const Tint& t) {
        return std::to_string(static_cast<int>(t.r)) + "," + std::to_string(static_cast<int>(t.g)) + "," + std::to_string(static_cast<int>(t.b));
    };
    std::vector<u8> ball;
    AUREA_CHECK(e.model_material_preset_preview(*shape, steel, 128, ball));
    const Tint icon = tint(ball);
    AUREA_CHECK_MSG(icon.saturation > 0.35 && icon.b > icon.r && icon.b > icon.g, ("bola " + text(icon)).c_str());
    AUREA_CHECK(e.apply_model_material_preset(*shape, steel));
    for (const u32 step : {0u, 1u, 2u, 3u}) {
        if (step == 1) AUREA_CHECK(e.set_studio_environment(1).ok());
        if (step == 2) (void)e.add_light(0);
        if (step == 3) AUREA_CHECK(e.set_scene3d_raytracing(2, 1.0f));
        std::vector<u8> img;
        u32 w = 0, h = 0;
        Status s = OkStatus;
        for (int i = 0; i < 4; ++i) {
            s = e.capture_frame_rgba(256, img, w, h);
            if (s.code() != Errc::Timeout) break;
        }
        AUREA_CHECK(s.ok());
        const Tint t = tint(img);
        AUREA_CHECK_MSG(t.saturation > 0.30 && t.b > t.r && t.b > t.g, ("passo " + std::to_string(step) + ": " + text(t)).c_str());
    }
    e.shutdown();
}

AUREA_TEST(GpuMaterialLobes, EveryLibraryMaterialDrawsAndGlassShowsTheBackground) {
    Engine e;
    EngineConfig ec;
    ec.backend = new vk::Backend();
    ec.backendConfig.enableValidation = false;
    ec.disableAutosave = true;
    ec.workerCount = 2;
    AUREA_CHECK(e.initialize(ec).ok());
    const f32 sky[4]{0.05f, 0.45f, 0.10f, 1.0f};
    AUREA_CHECK(e.new_project(256, 256, 30.0, nullptr, sky).ok());
    const auto shape = e.add_shape3d(static_cast<u32>(Shape3DKind::Sphere));
    AUREA_CHECK(shape.ok());
    if (!shape.ok()) { e.shutdown(); return; }
    const auto capture = [&] {
        std::vector<u8> rgba;
        u32 w = 0, h = 0;
        Status s = OkStatus;
        for (int i = 0; i < 4; ++i) {
            s = e.capture_frame_rgba(256, rgba, w, h);
            if (s.code() != Errc::Timeout) break;
        }
        AUREA_CHECK_MSG(s.ok(), ("captura: codigo " + std::to_string(static_cast<int>(s.code()))).c_str());
        return rgba;
    };
    const auto difference = [](const std::vector<u8>& a, const std::vector<u8>& b) {
        if (a.size() != b.size() || a.empty()) return 255.0;
        f64 sum = 0;
        for (usize i = 0; i < a.size(); ++i) sum += std::abs(static_cast<int>(a[i]) - static_cast<int>(b[i]));
        return sum / static_cast<f64>(a.size());
    };
    const u32 first = Engine::kModelMaterialPresets - static_cast<u32>(kMaterialLibrary.size());
    for (const u32 mode : {0u, 2u}) {
        AUREA_CHECK(e.set_scene3d_raytracing(mode, 1.0f));
        std::vector<std::vector<u8>> seen;
        for (u32 i = 0; i < kMaterialLibrary.size(); ++i) {
            AUREA_CHECK(e.apply_model_material_preset(*shape, first + i));
            std::vector<u8> img = capture();
            for (usize k = 0; k < seen.size(); ++k)
                AUREA_CHECK_MSG(difference(seen[k], img) > 0.2, ("iguais: " + std::to_string(k) + " e " + std::to_string(i)).c_str());
            seen.push_back(std::move(img));
        }
        // No centro da esfera de vidro o verde do fundo aparece; no concreto, não.
        const auto green = [](const std::vector<u8>& img) {
            const usize p = (128u * 256u + 128u) * 4u;
            return static_cast<int>(img[p + 1]) - std::max<int>(img[p], img[p + 2]);
        };
        if (seen[0].size() == 256u * 256u * 4u) AUREA_CHECK(green(seen[0]) > 30 && green(seen[12]) < 20);
    }
    e.shutdown();
}

// O fundo do vidro tem uma amostra por pixel e a tela tem várias: na silhueta de um
// objeto opaco atrás do vidro ele aparecia sem desvio, numa linha de 1 px.
AUREA_TEST(GpuMaterialLobes, GlassHidesTheUnbentSilhouetteBehindIt) {
    Engine e;
    EngineConfig ec;
    ec.backend = new vk::Backend();
    ec.backendConfig.enableValidation = false;
    ec.disableAutosave = true;
    ec.workerCount = 2;
    AUREA_CHECK(e.initialize(ec).ok());
    constexpr u32 kSize = 512;
    const f32 grey[4]{0.35f, 0.35f, 0.35f, 1.0f};
    AUREA_CHECK(e.new_project(kSize, kSize, 30.0, nullptr, grey).ok());
    Composition* comp = e.project()->timeline().composition(e.project()->timeline().current());
    const auto wall = e.add_shape3d(static_cast<u32>(Shape3DKind::Cube));
    const auto ball = e.add_shape3d(static_cast<u32>(Shape3DKind::Sphere));
    AUREA_CHECK(comp && wall.ok() && ball.ok());
    if (!comp || !wall.ok() || !ball.ok()) { e.shutdown(); return; }
    // Bloco vermelho que emite luz atrás da metade direita da esfera. A borda é pouco
    // inclinada: cruza os pixels em todas as frações de cobertura.
    Layer* red = comp->layer(LayerId::unpack(*wall));
    Layer* glass = comp->layer(LayerId::unpack(*ball));
    AUREA_CHECK(red && glass);
    if (!red || !glass) { e.shutdown(); return; }
    red->transform.position = Vec3{456.0f, 256.0f, 500.0f};
    red->transform.scale = Vec3{1.0f, 6.0f, 0.05f};
    red->transform.rotation = Vec3{0.0f, 0.0f, 3.0f};
    red->model.materials.clear();
    for (u32 i = 0; i < kShape3DMaxParts; ++i) {
        MaterialOverride o;
        o.materialIndex = i;
        o.mask = 1u | 2u | 4u | 16u | 32u | 64u | 128u | 256u | 512u;
        o.baseColor = Vec4{1.0f, 0.0f, 0.0f, 1.0f};
        o.metallic = 0.0f;
        o.roughness = 1.0f;
        o.emissive = Vec3{1.0f, 0.0f, 0.0f};
        o.emissiveStrength = 1.0f;
        red->model.materials.push_back(o);
    }
    glass->transform.position = Vec3{256.0f, 256.0f, 0.0f};
    const auto redness = [](const std::vector<u8>& img, u32 x, u32 y) {
        const usize p = (static_cast<usize>(y) * kSize + x) * 4u;
        return static_cast<int>(img[p]) - std::max<int>(img[p + 1], img[p + 2]);
    };
    const u32 first = Engine::kModelMaterialPresets - static_cast<u32>(kMaterialLibrary.size());
    for (const u32 preset : {0u, 2u}) {   // vidro e cristal (com dispersão)
        AUREA_CHECK(e.apply_model_material_preset(*ball, first + preset));
        for (const u32 mode : {0u, 2u}) {
            AUREA_CHECK(e.set_scene3d_raytracing(mode, 1.0f));
            std::vector<u8> img;
            u32 w = 0, h = 0;
            Status s = OkStatus;
            for (int i = 0; i < 4; ++i) {
                s = e.capture_frame_rgba(kSize, img, w, h);
                if (s.code() != Errc::Timeout) break;
            }
            AUREA_CHECK(s.ok() && w == kSize && h == kSize);
            if (!s.ok() || w != kSize || h != kSize) continue;
            if (const char* dir = std::getenv("AUREA_LOBE_DUMP")) {
                Image8 shown;
                shown.width = w;
                shown.height = h;
                shown.rgba = img;
                (void)write_png((fs::path(dir) / ("silhueta_" + std::to_string(preset) + "_" + std::to_string(mode) + ".png")).string(), shown);
            }
            // Fora do vidro a borda existe; dentro, em volta da mesma coluna, não há vermelho.
            u32 edge = 0;
            for (u32 x = 1; x < kSize && !edge; ++x)
                if (redness(img, x, 20) > 60) edge = x;
            AUREA_CHECK(edge > 256u && edge < 400u);
            int worst = 0;
            for (u32 y = 216; y < 296; ++y)
                for (u32 x = edge > 24 ? edge - 24 : 0; x < std::min(edge + 8, kSize); ++x) worst = std::max(worst, redness(img, x, y));
            AUREA_CHECK_MSG(worst < 12, ("material " + std::to_string(preset) + " modo " + std::to_string(mode) + ": vermelho sem desvio " +
                                         std::to_string(worst)).c_str());
        }
    }
    e.shutdown();
}
#endif
