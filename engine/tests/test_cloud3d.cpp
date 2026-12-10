// Nuvem 3D — kit de céu (scene3d/Cloud3D.hpp, efeito "aurea.shape3d.cloud").
//
//  CPU: cada tipo dá um desenho próprio, sementes diferentes dão formas
//  diferentes, a qualidade sobe o custo, o laço fecha sem emenda, o banco
//  enche a área, a nuvem nova nasce com o efeito e semente própria, a nuvem
//  antiga (sem efeito) fica no caminho antigo e o efeito sobrevive a salvar e
//  reabrir. Os shaders da nuvem traduzem para GLES e Metal.
//
//  GPU (Vulkan): sementes e tipos diferentes dão imagens diferentes e não
//  vazias, a direção da luz muda o lado claro e o quadro 0 do laço volta no
//  fim do ciclo. As imagens vão para AUREA_CLOUD_PNG_DIR (padrão:
//  <repo>/build/nuvens-1210) — nunca para o repositório.
#include "TestFramework.hpp"
#include "ShaderTranslate.hpp"
#include "aurea/Engine.hpp"
#include "aurea/command/Command.hpp"
#include "aurea/effects/EffectRegistry.hpp"
#include "aurea/project/Project.hpp"
#include "aurea/render/RuntimeShaders.hpp"
#include "aurea/scene3d/Cloud3D.hpp"
#include "aurea/scene3d/Shape3D.hpp"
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
namespace c3 = aurea::scene3d::cloud3d;

namespace {

fs::path cloud_engine_dir() { return fs::path(AUREA_TEST_DATA_DIR).parent_path().parent_path(); }

std::string cloud_read_text(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}

std::string cloud_expand_includes(const fs::path& path) {
    std::istringstream input(cloud_read_text(path));
    std::string result;
    for (std::string line; std::getline(input, line);) {
        const auto first = line.find_first_not_of(" \t");
        if (first != std::string::npos && line.compare(first, 8, "#include") == 0) {
            const auto quote = line.find('"', first + 8);
            const auto end = quote == std::string::npos ? quote : line.find('"', quote + 1);
            if (quote != std::string::npos && end != std::string::npos) {
                result += cloud_expand_includes(path.parent_path() / line.substr(quote + 1, end - quote - 1));
                result += '\n';
                continue;
            }
        }
        result += line + '\n';
    }
    return result;
}

c3::Draw one_draw(const c3::Settings& s, bool exportQuality = true) {
    std::vector<c3::Draw> out;
    c3::build_draws(s, exportQuality, out);
    AUREA_CHECK_EQ(out.size(), static_cast<usize>(1));
    return out.empty() ? c3::Draw{} : out.front();
}

f32 data_difference(const c3::Draw& a, const c3::Draw& b) {
    f32 d = 0.f;
    for (u32 i = 0; i < c3::kBlockVec4; ++i)
        d += std::fabs(a.data[i].x - b.data[i].x) + std::fabs(a.data[i].y - b.data[i].y)
           + std::fabs(a.data[i].z - b.data[i].z) + std::fabs(a.data[i].w - b.data[i].w);
    return d;
}

f32 lobe_difference(const c3::Draw& a, const c3::Draw& b) {
    f32 d = 0.f;
    for (u32 i = c3::kLobeBase; i < c3::kBlockVec4; ++i)
        d += std::fabs(a.data[i].x - b.data[i].x) + std::fabs(a.data[i].y - b.data[i].y)
           + std::fabs(a.data[i].z - b.data[i].z) + std::fabs(a.data[i].w - b.data[i].w);
    return d;
}

Composition* current_comp(Engine& e) { return e.project()->timeline().composition(e.project()->timeline().current()); }
Layer* layer_of(Engine& e, u64 id) { Composition* c = current_comp(e); return c ? c->layer(LayerId::unpack(id)) : nullptr; }

const EffectInstance* cloud_effect(const Layer* l) {
    if (!l) return nullptr;
    for (const auto& fx : l->effects) if (fx.type == effect_type_id(c3::kEffectKey)) return &fx;
    return nullptr;
}

bool set_param(Engine& e, u64 layer, u32 effect, u32 param, f32 value) {
    Command cmd;
    cmd.type = CommandType::EffectSetParam;
    cmd.effect_param.layer = LayerId::unpack(layer);
    cmd.effect_param.effect = EffectId{effect, 0};
    cmd.effect_param.paramIndex = param;
    cmd.effect_param.value = value;
    return e.apply_command(cmd).ok();
}

bool set_color(Engine& e, u64 layer, u32 effect, u32 param, f32 r, f32 g, f32 b) {
    Command cmd;
    cmd.type = CommandType::EffectSetColorParam;
    cmd.effect_color.layer = LayerId::unpack(layer);
    cmd.effect_color.effect = EffectId{effect, 0};
    cmd.effect_color.paramIndex = param;
    cmd.effect_color.r = r; cmd.effect_color.g = g; cmd.effect_color.b = b; cmd.effect_color.a = 1.f;
    return e.apply_command(cmd).ok();
}

std::string cloud_temp_file(const char* name) {
    const char* t = std::getenv("TEMP");
    return std::string(t ? t : ".") + "/" + name;
}

} // namespace

// -----------------------------------------------------------------------------
// CPU
// -----------------------------------------------------------------------------

AUREA_TEST(Cloud3D, EveryTypeIsNonEmptyAndDistinct) {
    std::vector<c3::Draw> draws;
    for (u32 t = 0; t < c3::kTypeCount; ++t) {
        c3::Settings s;
        s.type = s.blendType = t;
        const c3::Draw d = one_draw(s);
        AUREA_CHECK_MSG(c3::type_key(t) != nullptr, "tipo sem chave");
        AUREA_CHECK(d.head.x == 1.f);
        AUREA_CHECK(d.data[0].x > 0.f && d.data[0].y > 0.f && d.data[0].z > 0.f);
        const u32 lobes = static_cast<u32>(d.data[0].w);
        AUREA_CHECK(lobes >= 1 && lobes <= c3::kMaxLobes);
        u32 alive = 0;
        for (u32 i = 0; i < lobes; ++i) alive += d.data[c3::kLobeBase + i].w > 0.f ? 1u : 0u;
        AUREA_CHECK_MSG(alive >= 1, c3::type_key(t));
        // Lóbulos dentro da caixa (a borda nunca corta um lóbulo).
        for (u32 i = 0; i < lobes; ++i) {
            const Vec4 l = d.data[c3::kLobeBase + i];
            AUREA_CHECK(std::fabs(l.x) <= .5f * d.data[0].x + 1e-4f);
            AUREA_CHECK(std::fabs(l.y) <= .5f * d.data[0].y + 1e-4f);
            AUREA_CHECK(std::fabs(l.z) <= .5f * d.data[0].z + 1e-4f);
        }
        for (const c3::Draw& other : draws) AUREA_CHECK(data_difference(d, other) > 1e-3f);
        draws.push_back(d);
    }
    AUREA_CHECK_EQ(c3::type_group(0), 0u);
    AUREA_CHECK_EQ(c3::type_group(7), 1u);
    AUREA_CHECK_EQ(c3::type_group(10), 2u);
    AUREA_CHECK_EQ(c3::type_group(11), 3u);
    AUREA_CHECK_EQ(c3::type_group(19), 4u);
}

AUREA_TEST(Cloud3D, SeedsGiveDifferentShapesAndAreDeterministic) {
    c3::Settings a, b, a2;
    a.seed = 1; b.seed = 2; a2.seed = 1;
    const c3::Draw da = one_draw(a), db = one_draw(b), da2 = one_draw(a2);
    AUREA_CHECK(lobe_difference(da, db) > 1e-2f);
    AUREA_CHECK(data_difference(da, da2) == 0.f);
    // Transformar até a semente de destino: 100 % = a outra semente.
    c3::Settings m = a;
    m.morphSeed = 2;
    m.morph = 1.f;
    AUREA_CHECK(lobe_difference(one_draw(m), db) < 1e-3f);
    m.morph = .5f;
    const f32 half = lobe_difference(one_draw(m), da);
    AUREA_CHECK(half > 0.f && half < lobe_difference(da, db));
    // Novas sementes nunca repetem em sequência.
    const u32 s1 = c3::fresh_seed(), s2 = c3::fresh_seed();
    AUREA_CHECK(s1 != s2 && s1 >= 1 && s2 >= 1);
}

AUREA_TEST(Cloud3D, BlendGoesFromTypeAToTypeB) {
    c3::Settings a;
    a.type = 0; a.blendType = 11;
    c3::Settings b = a;
    b.type = 11;
    const c3::Draw da = one_draw(a), db = one_draw(b);
    c3::Settings mid = a;
    mid.blend = .5f;
    const c3::Draw dm = one_draw(mid);
    // Caixa a meio caminho entre as duas.
    for (int k = 0; k < 3; ++k) {
        const f32 lo = std::min((&da.data[0].x)[k], (&db.data[0].x)[k]) - 1e-4f;
        const f32 hi = std::max((&da.data[0].x)[k], (&db.data[0].x)[k]) + 1e-4f;
        AUREA_CHECK((&dm.data[0].x)[k] >= lo && (&dm.data[0].x)[k] <= hi);
    }
    c3::Settings full = a;
    full.blend = 1.f;
    const c3::Draw df = one_draw(full);
    for (int k = 0; k < 3; ++k) AUREA_CHECK(std::fabs((&df.data[0].x)[k] - (&db.data[0].x)[k]) < 1e-4f);
}

AUREA_TEST(Cloud3D, QualityLevelsRaiseStepsAndCost) {
    f32 cost = 0.f;
    u32 steps = 0;
    for (u32 q = 0; q < c3::kQualityCount; ++q) {
        const c3::Budget b = c3::quality_budget(q);
        AUREA_CHECK(b.steps > steps);
        AUREA_CHECK(c3::quality_cost(q) > cost);
        steps = b.steps;
        cost = c3::quality_cost(q);
    }
    // Prévia: a qualidade da edição; export: a escolhida.
    c3::Settings s;
    s.quality = 3; s.editQuality = 0;
    const c3::Draw preview = one_draw(s, false), final = one_draw(s, true);
    AUREA_CHECK_EQ(static_cast<u32>(preview.head.y), c3::quality_budget(0).steps);
    AUREA_CHECK_EQ(static_cast<u32>(final.head.y), c3::quality_budget(3).steps);
    AUREA_CHECK(final.head.z > preview.head.z && final.head.w > preview.head.w);
    // A edição nunca passa da qualidade final.
    s.quality = 1; s.editQuality = 3;
    AUREA_CHECK_EQ(static_cast<u32>(one_draw(s, false).head.y), c3::quality_budget(1).steps);
}

AUREA_TEST(Cloud3D, LoopClosesWithoutASeam) {
    c3::Settings s;
    s.loop = true; s.loopLength = 4.f;
    s.drift = .7f; s.billow = .8f; s.tear = .5f; s.windDir = 35.f;
    s.seconds = 0.0;
    const c3::Draw start = one_draw(s);
    s.seconds = 4.0;
    const c3::Draw end = one_draw(s);
    AUREA_CHECK(data_difference(start, end) < 1e-4f);
    // Logo antes do fim: o ruído é o do começo do ciclo (o peso do ciclo
    // anterior chega a 1 e ele é o fluxo de t = 0) e os lóbulos voltam.
    s.seconds = 4.0 - 1e-3;
    const c3::Draw almost = one_draw(s);
    AUREA_CHECK(almost.data[9].w > .999f);
    for (int k = 0; k < 3; ++k) {
        AUREA_CHECK(std::fabs((&almost.data[11].x)[k] - (&start.data[9].x)[k]) < 1e-3f);
        AUREA_CHECK(std::fabs((&almost.data[12].x)[k] - (&start.data[10].x)[k]) < 1e-3f);
    }
    AUREA_CHECK(lobe_difference(almost, start) < 1e-2f);
    // No meio do ciclo a nuvem anda.
    s.seconds = 2.0;
    AUREA_CHECK(data_difference(one_draw(s), start) > 1e-2f);
    // Sem laço o tempo segue (não volta).
    s.loop = false;
    s.seconds = 4.0;
    const c3::Draw free4 = one_draw(s);
    s.seconds = 0.0;
    AUREA_CHECK(data_difference(free4, one_draw(s)) > 1e-2f);
}

AUREA_TEST(Cloud3D, BankFillsTheAreaWithMixedClouds) {
    c3::Settings s;
    s.bank = true; s.bankCount = 6; s.bankVariety = 1.f; s.bankArea = 4.f;
    std::vector<c3::Draw> out;
    c3::build_draws(s, true, out);
    AUREA_CHECK_EQ(out.size(), static_cast<usize>(6));
    f32 minX = 1e9f, maxX = -1e9f;
    for (usize i = 0; i < out.size(); ++i) {
        minX = std::min(minX, out[i].center.x);
        maxX = std::max(maxX, out[i].center.x);
        for (usize j = 0; j < i; ++j) AUREA_CHECK(lobe_difference(out[i], out[j]) > 1e-3f);
    }
    AUREA_CHECK(maxX - minX > 1.5f);
}

AUREA_TEST(Cloud3D, NewCloudCarriesTheEffectOldCloudKeepsTheOldPath) {
    Engine e;
    EngineConfig ec;
    ec.workerCount = 1;
    ec.disableAutosave = true;
    AUREA_CHECK(e.initialize(ec).ok());
    AUREA_CHECK(e.new_project(320, 180, 30.0, nullptr).ok());
    const auto a = e.add_shape3d(static_cast<u32>(Shape3DKind::Cloud), "Nuvem A");
    const auto b = e.add_shape3d(static_cast<u32>(Shape3DKind::Cloud), "Nuvem B");
    const auto cube = e.add_shape3d(static_cast<u32>(Shape3DKind::Cube), "Cubo");
    AUREA_CHECK(a.ok() && b.ok() && cube.ok());
    if (!a.ok() || !b.ok() || !cube.ok()) return;
    const EffectInstance* fa = cloud_effect(layer_of(e, *a));
    const EffectInstance* fb = cloud_effect(layer_of(e, *b));
    AUREA_CHECK(fa && fb);
    if (!fa || !fb) return;
    AUREA_CHECK(fa->params[c3::kSeed].constant.as_float() != fb->params[c3::kSeed].constant.as_float());
    AUREA_CHECK(cloud_effect(layer_of(e, *cube)) == nullptr);
    // O efeito só entra em nuvem.
    Command add;
    add.type = CommandType::EffectAdd;
    add.effect_add.layer = LayerId::unpack(*cube);
    add.effect_add.effectType = effect_type_id(c3::kEffectKey);
    add.effect_add.index = kInvalidIndex;
    AUREA_CHECK(!e.apply_command(add).ok());
    // Uma vez por nuvem.
    add.effect_add.layer = LayerId::unpack(*a);
    AUREA_CHECK(!e.apply_command(add).ok());

    // Nuvem antiga: sem o efeito, nada muda (o shader segue no caminho antigo).
    const u32 effectId = fb->id;
    Command remove;
    remove.type = CommandType::EffectRemove;
    remove.effect_ref.layer = LayerId::unpack(*b);
    remove.effect_ref.effect = EffectId{effectId, 0};
    AUREA_CHECK(e.apply_command(remove).ok());
    AUREA_CHECK(c3::evaluate(*layer_of(e, *b), 0.0, 30.0) == nullptr);
    // Pôr de novo (como o seletor de tipo faz numa nuvem antiga).
    add.effect_add.layer = LayerId::unpack(*b);
    AUREA_CHECK(e.apply_command(add).ok());
    AUREA_CHECK(c3::evaluate(*layer_of(e, *b), 0.0, 30.0) != nullptr);
    // A nuvem nasce num passo só de Desfazer (camada + efeito).
    Command undo;
    undo.type = CommandType::Undo;
    AUREA_CHECK(e.apply_command(undo).ok());   // tira o efeito de novo
    AUREA_CHECK(e.apply_command(undo).ok());   // volta o efeito removido
    AUREA_CHECK(cloud_effect(layer_of(e, *b)) != nullptr);
    e.shutdown();
}

AUREA_TEST(Cloud3D, EffectSurvivesSaveAndReopen) {
    Engine e;
    EngineConfig ec;
    ec.workerCount = 1;
    ec.disableAutosave = true;
    AUREA_CHECK(e.initialize(ec).ok());
    AUREA_CHECK(e.new_project(320, 180, 30.0, nullptr).ok());
    const auto id = e.add_shape3d(static_cast<u32>(Shape3DKind::Cloud), "Nuvem");
    AUREA_CHECK(id.ok());
    if (!id.ok()) return;
    const EffectInstance* fx = cloud_effect(layer_of(e, *id));
    AUREA_CHECK(fx != nullptr);
    if (!fx) return;
    const u32 effect = fx->id;
    AUREA_CHECK(set_param(e, *id, effect, c3::kType, 11.f));
    AUREA_CHECK(set_param(e, *id, effect, c3::kSeed, 777.f));
    AUREA_CHECK(set_param(e, *id, effect, c3::kBlendType, 3.f));
    AUREA_CHECK(set_param(e, *id, effect, c3::kBlend, 35.f));
    AUREA_CHECK(set_param(e, *id, effect, c3::kEdge, 40.f));
    AUREA_CHECK(set_param(e, *id, effect, c3::kWidth, 180.f));
    AUREA_CHECK(set_param(e, *id, effect, c3::kWindDir, 120.f));
    AUREA_CHECK(set_param(e, *id, effect, c3::kLoop, 1.f));
    AUREA_CHECK(set_param(e, *id, effect, c3::kQuality, 3.f));
    AUREA_CHECK(set_param(e, *id, effect, c3::kBank, 1.f));
    AUREA_CHECK(set_color(e, *id, effect, c3::kLitTint, 1.f, .7f, .4f));
    const auto before = c3::evaluate(*layer_of(e, *id), 0.0, 30.0);
    AUREA_CHECK(before != nullptr);
    if (!before) return;
    AUREA_CHECK_EQ(before->type, 11u);
    AUREA_CHECK_EQ(before->seed, 777u);
    const std::string path = cloud_temp_file("aurea_teste_nuvem3d.aurea");
    AUREA_CHECK(e.save_project(path.c_str()).ok());
    AUREA_CHECK(e.load_project(path.c_str()).ok());
    const auto after = c3::evaluate(*layer_of(e, *id), 0.0, 30.0);
    AUREA_CHECK(after != nullptr);
    if (!after) return;
    AUREA_CHECK_EQ(after->type, before->type);
    AUREA_CHECK_EQ(after->seed, before->seed);
    AUREA_CHECK_EQ(after->blendType, before->blendType);
    AUREA_CHECK(std::fabs(after->blend - before->blend) < 1e-5f);
    AUREA_CHECK(std::fabs(after->edge - before->edge) < 1e-5f);
    AUREA_CHECK(std::fabs(after->width - before->width) < 1e-5f);
    AUREA_CHECK(std::fabs(after->windDir - before->windDir) < 1e-4f);
    AUREA_CHECK(after->loop && after->bank);
    AUREA_CHECK_EQ(after->quality, 3u);
    AUREA_CHECK(std::fabs(after->litTint.y - .7f) < 1e-4f);
    std::vector<c3::Draw> d0, d1;
    c3::build_draws(*before, true, d0);
    c3::build_draws(*after, true, d1);
    AUREA_CHECK_EQ(d0.size(), d1.size());
    for (usize i = 0; i < std::min(d0.size(), d1.size()); ++i) AUREA_CHECK(data_difference(d0[i], d1[i]) < 1e-4f);
    e.shutdown();
    std::remove(path.c_str());
}

AUREA_TEST(ShaderTranslate, Cloud3DShadersTranslateForGlesAndMetal) {
    if (!runtime_shaders::compiler_available()) {
        std::printf("(runtime shader compiler unavailable) ");
        return;
    }
    const fs::path dir = cloud_engine_dir() / "shaders" / "scene3d";
    struct Case { const char* file; ShaderStage stage; const char* entry; };
    for (const Case c : {Case{"cloud.frag", ShaderStage::Fragment, "fs_main"}, Case{"cloud.vert", ShaderStage::Vertex, "vs_main"}}) {
        const std::string source = cloud_expand_includes(dir / c.file);
        AUREA_CHECK(source.find("cloudHead") != std::string::npos);
        const runtime_shaders::SourcePart parts[]{{c.file, source}};
        std::vector<u32> spirv;
        std::string error;
        const bool compiled = runtime_shaders::compile_glsl(c.stage, parts, spirv, error);
        AUREA_CHECK_MSG(compiled, error.c_str());
        if (!compiled) continue;
        std::string essl, msl;
        AUREA_CHECK_MSG(xlate::spirv_to_essl(spirv.data(), spirv.size(), essl, error), error.c_str());
        AUREA_CHECK(essl.find("#version 310 es") != std::string::npos);
        if (xlate::msl_available()) {
            u32 group[3]{};
            AUREA_CHECK_MSG(xlate::spirv_to_msl(spirv.data(), spirv.size(), c.entry, 0xffffffffu, group, msl, error),
                            error.c_str());
            AUREA_CHECK(!msl.empty());
        }
    }
}

// -----------------------------------------------------------------------------
// GPU
// -----------------------------------------------------------------------------
#if defined(AUREA_TEST_VULKAN)
using namespace aurea::test;
namespace {

struct CloudRig {
    Engine e;
    bool ok = false;
    u64 cloud = 0;
    u32 effect = 0;
    CloudRig(u32 w, u32 h) {
        EngineConfig ec;
        ec.backend = new vk::Backend();
        ec.backendConfig.enableValidation = false;
        ec.disableAutosave = true;
        ec.workerCount = 2;
        ok = e.initialize(ec).ok();
        // Céu: azul de fim de tarde, para a nuvem aparecer como no app.
        const f32 sky[4]{0.20f, 0.36f, 0.62f, 1.0f};
        ok = ok && e.new_project(w, h, 30.0, nullptr, sky).ok();
        if (!ok) return;
        const auto id = e.add_shape3d(static_cast<u32>(Shape3DKind::Cloud), "Nuvem");
        ok = id.ok();
        if (!ok) return;
        cloud = *id;
        const EffectInstance* fx = cloud_effect(layer_of(e, cloud));
        ok = fx != nullptr;
        if (ok) effect = fx->id;
        // Qualidade igual na prévia e no export (o teste usa o export).
        ok = ok && set(c3::kSeed, 1.f) && set(c3::kQuality, 2.f);
    }
    ~CloudRig() { e.shutdown(); }
    bool set(u32 param, f32 value) { return set_param(e, cloud, effect, param, value); }
    void seek(i64 frame) {
        Command s{};
        s.type = CommandType::PlaybackSeek;
        s.seek.time = tick_at(FrameIndex{frame}, 30.0);
        AUREA_CHECK(e.apply_command(s).ok());
    }
    Image8 capture(u32 maxDim) {
        Image8 img;
        std::vector<u8> rgba;
        u32 w = 0, h = 0;
        AUREA_CHECK(e.capture_frame_rgba(maxDim, rgba, w, h).ok());
        img.width = w;
        img.height = h;
        img.rgba = std::move(rgba);
        return img;
    }
};

fs::path png_dir() {
    const char* env = std::getenv("AUREA_CLOUD_PNG_DIR");
    const fs::path dir = env && *env ? fs::path(env) : cloud_engine_dir().parent_path() / "build" / "nuvens-1210";
    std::error_code ec;
    fs::create_directories(dir, ec);
    return dir;
}

/// Diferença média por canal RGB (0..255).
f32 mean_difference(const Image8& a, const Image8& b) {
    if (a.rgba.size() != b.rgba.size() || a.rgba.empty()) return 255.f;
    f64 sum = 0.0;
    for (usize i = 0; i < a.rgba.size(); i += 4)
        for (usize k = 0; k < 3; ++k) sum += std::abs(static_cast<int>(a.rgba[i + k]) - static_cast<int>(b.rgba[i + k]));
    return static_cast<f32>(sum / (static_cast<f64>(a.rgba.size() / 4) * 3.0));
}

/// Fração de pixels que diferem do céu vazio.
f32 cloud_coverage(const Image8& img, const Image8& empty) {
    if (img.rgba.size() != empty.rgba.size()) return 0.f;
    u32 n = 0;
    for (usize i = 0; i < img.rgba.size(); i += 4) {
        int d = 0;
        for (usize k = 0; k < 3; ++k) d = std::max(d, std::abs(static_cast<int>(img.rgba[i + k]) - static_cast<int>(empty.rgba[i + k])));
        n += d > 10 ? 1u : 0u;
    }
    return static_cast<f32>(n) / static_cast<f32>(std::max<usize>(1, img.rgba.size() / 4));
}

/// Pixel da nuvem (difere do céu vazio).
bool is_cloud(const Image8& img, const Image8& empty, u32 x, u32 y) {
    const usize i = (static_cast<usize>(y) * img.width + x) * 4;
    int d = 0;
    for (usize k = 0; k < 3; ++k) d = std::max(d, std::abs(static_cast<int>(img.rgba[i + k]) - static_cast<int>(empty.rgba[i + k])));
    return d > 10;
}

f64 luma(const Image8& img, u32 x, u32 y) {
    const usize i = (static_cast<usize>(y) * img.width + x) * 4;
    return .2126 * img.rgba[i] + .7152 * img.rgba[i + 1] + .0722 * img.rgba[i + 2];
}

/// Brilho médio do terço de cima da nuvem menos o do terço de baixo.
f32 top_minus_bottom(const Image8& img, const Image8& empty) {
    u32 y0 = img.height, y1 = 0;
    for (u32 y = 0; y < img.height; ++y)
        for (u32 x = 0; x < img.width; ++x)
            if (is_cloud(img, empty, x, y)) { y0 = std::min(y0, y); y1 = std::max(y1, y); }
    if (y1 <= y0 + 3) return 0.f;
    const u32 h = y1 - y0;
    f64 top = 0, bottom = 0;
    u32 nt = 0, nb = 0;
    for (u32 y = y0; y <= y1; ++y)
        for (u32 x = 0; x < img.width; ++x) {
            if (!is_cloud(img, empty, x, y)) continue;
            if (y < y0 + h / 3) { top += luma(img, x, y); ++nt; }
            else if (y > y1 - h / 3) { bottom += luma(img, x, y); ++nb; }
        }
    return static_cast<f32>((nt ? top / nt : 0.0) - (nb ? bottom / nb : 0.0));
}

/// Brilho médio da borda (pixel da nuvem a até 3 px do céu) menos o do miolo.
f32 edge_minus_core(const Image8& img, const Image8& empty) {
    f64 edge = 0, core = 0;
    u32 ne = 0, nc = 0;
    for (u32 y = 3; y + 3 < img.height; ++y)
        for (u32 x = 3; x + 3 < img.width; ++x) {
            if (!is_cloud(img, empty, x, y)) continue;
            bool nearSky = false;
            for (int dy = -3; dy <= 3 && !nearSky; ++dy)
                for (int dx = -3; dx <= 3 && !nearSky; ++dx)
                    nearSky = !is_cloud(img, empty, x + dx, y + dy);
            if (nearSky) { edge += luma(img, x, y); ++ne; } else { core += luma(img, x, y); ++nc; }
        }
    return static_cast<f32>((ne ? edge / ne : 0.0) - (nc ? core / nc : 0.0));
}

/// Brilho médio da nuvem na metade esquerda menos o da direita.
f32 left_minus_right(const Image8& img, const Image8& empty) {
    f64 left = 0, right = 0;
    u32 nl = 0, nr = 0;
    for (u32 y = 0; y < img.height; ++y)
        for (u32 x = 0; x < img.width; ++x) {
            const usize i = (static_cast<usize>(y) * img.width + x) * 4;
            int d = 0;
            for (usize k = 0; k < 3; ++k) d = std::max(d, std::abs(static_cast<int>(img.rgba[i + k]) - static_cast<int>(empty.rgba[i + k])));
            if (d <= 10) continue;
            const f64 lum = .2126 * img.rgba[i] + .7152 * img.rgba[i + 1] + .0722 * img.rgba[i + 2];
            if (x < img.width / 2) { left += lum; ++nl; } else { right += lum; ++nr; }
        }
    return static_cast<f32>((nl ? left / nl : 0.0) - (nr ? right / nr : 0.0));
}

} // namespace

AUREA_TEST(Cloud3DGpu, SeedsAndTypesRenderDifferentNonEmptyClouds) {
    CloudRig rig(480, 270);
    if (!rig.ok) { std::printf("(sem GPU Vulkan: pulado) "); return; }
    const fs::path dir = png_dir();
    Layer* l = layer_of(rig.e, rig.cloud);
    AUREA_CHECK(l != nullptr);
    if (!l) return;
    l->visible = false;
    const Image8 empty = rig.capture(480);
    l->visible = true;

    const Image8 seed1 = rig.capture(480);
    AUREA_CHECK(rig.set(c3::kSeed, 2.f));
    const Image8 seed2 = rig.capture(480);
    AUREA_CHECK(write_png((dir / "semente-1.png").string(), seed1));
    AUREA_CHECK(write_png((dir / "semente-2.png").string(), seed2));
    const f32 seedDiff = mean_difference(seed1, seed2);
    std::printf("\n    sementes 1 x 2: diferenca media %.2f", seedDiff);
    AUREA_CHECK(seedDiff > .5f);
    AUREA_CHECK(rig.set(c3::kSeed, 1.f));

    // Vista de baixo e mais perto (como se olha o céu): as camadas finas
    // (altas, véus) deixam de aparecer só de perfil.
    l->transform.rotation.x = -22.f;
    l->transform.scale = Vec3{1.6f, 1.6f, 1.f};
    // As prévias dos tipos saem em Ultra (a qualidade do export final).
    AUREA_CHECK(rig.set(c3::kQuality, 3.f));
    rig.e.request_render();
    std::vector<Image8> shots;
    for (u32 t = 0; t < c3::kTypeCount; ++t) {
        AUREA_CHECK(rig.set(c3::kType, static_cast<f32>(t)));
        Image8 img = rig.capture(480);
        const f32 cov = cloud_coverage(img, empty);
        std::printf("\n    %-18s cobertura %.3f", c3::type_key(t), cov);
        AUREA_CHECK_MSG(cov > .01f, c3::type_key(t));
        char name[64];
        std::snprintf(name, sizeof(name), "tipo-%02u-%s-v3.png", t, c3::type_key(t));
        AUREA_CHECK(write_png((dir / name).string(), img));
        for (usize k = 0; k < shots.size(); ++k) {
            const f32 d = mean_difference(img, shots[k]);
            if (d <= .3f) std::printf("\n    parecidos: %s x %s (%.2f)", c3::type_key(t), c3::type_key(static_cast<u32>(k)), d);
            AUREA_CHECK(d > .3f);
        }
        shots.push_back(std::move(img));
    }
}

AUREA_TEST(Cloud3DGpu, LightDirectionMovesTheLitSide) {
    CloudRig rig(480, 270);
    if (!rig.ok) { std::printf("(sem GPU Vulkan: pulado) "); return; }
    const fs::path dir = png_dir();
    Layer* l = layer_of(rig.e, rig.cloud);
    if (!l) return;
    l->visible = false;
    const Image8 empty = rig.capture(480);
    l->visible = true;
    // Luz padrão (sol de cima): a base fica visivelmente mais escura que o topo.
    const Image8 standard = rig.capture(480);
    AUREA_CHECK(write_png((dir / "luz-padrao.png").string(), standard));
    const f32 topBottom = top_minus_bottom(standard, empty);
    std::printf("\n    topo-base (luz padrao): %.2f", topBottom);
    AUREA_CHECK(topBottom > 12.f);
    const auto light = rig.e.add_light(0);
    AUREA_CHECK(light.ok());
    if (!light.ok()) return;
    Layer* sun = layer_of(rig.e, *light);
    if (!sun) return;
    sun->transform.rotation = Vec3{0.f, 75.f, 0.f};
    const Image8 a = rig.capture(480);
    sun->transform.rotation = Vec3{0.f, -75.f, 0.f};
    const Image8 b = rig.capture(480);
    AUREA_CHECK(write_png((dir / "luz-lado-a.png").string(), a));
    AUREA_CHECK(write_png((dir / "luz-lado-b.png").string(), b));
    const f32 sa = left_minus_right(a, empty), sb = left_minus_right(b, empty);
    std::printf("\n    esquerda-direita: luz A %.2f, luz B %.2f", sa, sb);
    AUREA_CHECK(sa * sb < 0.f);
    AUREA_CHECK(std::fabs(sa - sb) > 4.f);
    // Pôr do sol: tinta quente no lado iluminado.
    AUREA_CHECK(set_color(rig.e, rig.cloud, rig.effect, c3::kLitTint, 1.f, .55f, .3f));
    sun->transform.rotation = Vec3{-10.f, 75.f, 0.f};
    AUREA_CHECK(write_png((dir / "luz-por-do-sol.png").string(), rig.capture(480)));
    // Contraluz: o sol baixo atrás da nuvem acende a borda (borda prateada).
    AUREA_CHECK(set_color(rig.e, rig.cloud, rig.effect, c3::kLitTint, 1.f, 1.f, 1.f));
    sun->transform.rotation = Vec3{15.f, 180.f, 0.f};
    const Image8 back = rig.capture(480);
    AUREA_CHECK(write_png((dir / "luz-contraluz.png").string(), back));
    const f32 rim = edge_minus_core(back, empty);
    std::printf("\n    borda-miolo (contraluz): %.2f", rim);
    AUREA_CHECK(rim > 4.f);
}

AUREA_TEST(Cloud3DGpu, LoopFrameZeroComesBackAtTheLoopLength) {
    CloudRig rig(320, 180);
    if (!rig.ok) { std::printf("(sem GPU Vulkan: pulado) "); return; }
    const fs::path dir = png_dir();
    AUREA_CHECK(rig.set(c3::kLoop, 1.f));
    AUREA_CHECK(rig.set(c3::kLoopLength, 2.f));
    AUREA_CHECK(rig.set(c3::kDrift, 80.f));
    AUREA_CHECK(rig.set(c3::kBillow, 80.f));
    AUREA_CHECK(rig.set(c3::kTear, 50.f));
    rig.seek(0);
    const Image8 f0 = rig.capture(320);
    rig.seek(30);
    const Image8 f30 = rig.capture(320);
    rig.seek(59);
    const Image8 f59 = rig.capture(320);
    rig.seek(60);
    const Image8 f60 = rig.capture(320);
    AUREA_CHECK(write_png((dir / "laco-quadro-00.png").string(), f0));
    AUREA_CHECK(write_png((dir / "laco-quadro-30.png").string(), f30));
    AUREA_CHECK(write_png((dir / "laco-quadro-60.png").string(), f60));
    const f32 dEnd = mean_difference(f0, f60), dMid = mean_difference(f0, f30), dLast = mean_difference(f0, f59);
    std::printf("\n    laco: 0x60 %.3f, 0x59 %.3f, 0x30 %.3f", dEnd, dLast, dMid);
    AUREA_CHECK(dEnd < .05f);
    AUREA_CHECK(dMid > .1f);
    AUREA_CHECK(dLast < dMid * .6f);
}

AUREA_TEST(Cloud3DGpu, BankQualityAndEditPreviewRender) {
    CloudRig rig(480, 270);
    if (!rig.ok) { std::printf("(sem GPU Vulkan: pulado) "); return; }
    const fs::path dir = png_dir();
    Layer* l = layer_of(rig.e, rig.cloud);
    if (!l) return;
    l->visible = false;
    const Image8 empty = rig.capture(480);
    l->visible = true;
    l->transform.scale = Vec3{.55f, .55f, .55f};
    AUREA_CHECK(rig.set(c3::kBank, 1.f));
    AUREA_CHECK(rig.set(c3::kBankCount, 6.f));
    const Image8 bank = rig.capture(480);
    AUREA_CHECK(write_png((dir / "banco.png").string(), bank));
    AUREA_CHECK(cloud_coverage(bank, empty) > .03f);
    AUREA_CHECK(rig.set(c3::kBank, 0.f));
    l->transform.scale = Vec3{1.f, 1.f, 1.f};
    for (u32 q = 0; q < c3::kQualityCount; ++q) {
        AUREA_CHECK(rig.set(c3::kQuality, static_cast<f32>(q)));
        char name[48];
        std::snprintf(name, sizeof(name), "qualidade-%u.png", q);
        AUREA_CHECK(write_png((dir / name).string(), rig.capture(480)));
    }
    // Mistura Cúmulo → Cúmulo-nimbo e bordas com fiapos.
    AUREA_CHECK(rig.set(c3::kBlendType, 11.f));
    AUREA_CHECK(rig.set(c3::kBlend, 50.f));
    AUREA_CHECK(write_png((dir / "mistura-cumulo-cumulonimbo.png").string(), rig.capture(480)));
    AUREA_CHECK(rig.set(c3::kBlend, 0.f));
    AUREA_CHECK(rig.set(c3::kEdge, 100.f));
    AUREA_CHECK(rig.set(c3::kTear, 80.f));
    AUREA_CHECK(write_png((dir / "fiapos.png").string(), rig.capture(480)));
}

#endif
