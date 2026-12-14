// Terreno 3D procedural (scene3d/Terrain.hpp, 1.1.5): geração determinística,
// faixas dos presets, erosão dentro dos limites, receita ida-e-volta, mapas de
// altura PNG/RAW 16 bits, pincéis de esculpir, a API do motor (criar, editar
// num gesto = um desfazer, salvar e reabrir) e — com GPU — o terreno na prévia
// e no export como imagem.
#include "TestFramework.hpp"
#include "ImageIO.hpp"
#if defined(AUREA_TEST_VULKAN)
#include "VulkanBackend.hpp"
#endif

#include "aurea/Engine.hpp"
#include "aurea/export/ImageEncode.hpp"
#include "aurea/scene3d/Shape3D.hpp"
#include "aurea/scene3d/Terrain.hpp"
#include "tinyexr.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>
#include <thread>
#include <vector>

using namespace aurea;
using namespace aurea::scene3d;

namespace {

std::string temp_file(const char* name) {
    const char* t = std::getenv("TEMP");
    return std::string(t ? t : ".") + "/" + name;
}

TerrainSpec small(TerrainPreset preset, u32 resolution = 96) {
    TerrainSpec s = default_terrain(preset);
    s.resolution = resolution;
    s.textureSize = 512;
    return s;
}

f32 stddev_m(const std::vector<f32>& h, f32 maxHeight) {
    f64 mean = 0;
    for (f32 v : h) mean += v;
    mean /= static_cast<f64>(h.size());
    f64 var = 0;
    for (f32 v : h) var += (v - mean) * (v - mean);
    return static_cast<f32>(std::sqrt(var / static_cast<f64>(h.size()))) * maxHeight;
}

/// Maior inclinação entre vizinhos (altura normalizada por célula).
f32 max_step(const std::vector<f32>& h, u32 N) {
    f32 m = 0;
    for (u32 j = 0; j + 1 < N; ++j)
        for (u32 i = 0; i + 1 < N; ++i) {
            const f32 c = h[j * N + i];
            m = std::max({m, std::fabs(c - h[j * N + i + 1]), std::fabs(c - h[(j + 1) * N + i])});
        }
    return m;
}

} // namespace

AUREA_TEST(Terrain, SameSeedSameHeightsAndOtherSeedDiffers) {
    TerrainSpec a = small(TerrainPreset::Mountains, 80);
    const std::vector<f32> first = generate_terrain_heights(a);
    // Tira a receita do cache (guarda 3): a segunda geração é feita de novo.
    for (u32 seed = 100; seed < 104; ++seed) {
        TerrainSpec other = a;
        other.noise.seed = seed;
        (void)generate_terrain_heights(other);
    }
    const std::vector<f32> again = generate_terrain_heights(a);
    AUREA_CHECK_EQ(first.size(), static_cast<usize>(80 * 80));
    AUREA_CHECK(first == again);
    TerrainSpec b = a;
    b.noise.seed = 4242;
    const std::vector<f32> other = generate_terrain_heights(b);
    usize differ = 0;
    for (usize i = 0; i < first.size() && i < other.size(); ++i) differ += std::fabs(first[i] - other[i]) > 1e-3f;
    AUREA_CHECK(differ > first.size() / 2);
    // Cada tipo de ruído também é determinístico e diferente dos outros.
    for (TerrainNoise type : {TerrainNoise::Perlin, TerrainNoise::Ridged, TerrainNoise::Voronoi}) {
        TerrainSpec t = a;
        t.noise.type = type;
        t.hydraulic = t.thermal = 0;
        const auto h1 = generate_terrain_heights(t);
        AUREA_CHECK(h1 == generate_terrain_heights(t));
        AUREA_CHECK(std::all_of(h1.begin(), h1.end(), [](f32 v) { return std::isfinite(v) && v >= 0.0f && v <= 1.0f; }));
    }
}

AUREA_TEST(Terrain, PresetsStayInRangeWithTheirCharacter) {
    f32 mountainsStd = 0, plainsStd = 0;
    for (u32 p = 0; p < kTerrainPresetCount; ++p) {
        const TerrainSpec s = small(static_cast<TerrainPreset>(p));
        const auto h = generate_terrain_heights(s);
        AUREA_CHECK_EQ(h.size(), static_cast<usize>(s.resolution) * s.resolution);
        const auto [lo, hi] = std::minmax_element(h.begin(), h.end());
        std::printf("\n    %-9s alturas %.3f..%.3f, desvio %.3f m", terrain_preset_key(static_cast<TerrainPreset>(p)),
                    static_cast<double>(*lo), static_cast<double>(*hi), static_cast<double>(stddev_m(h, s.maxHeight)));
        AUREA_CHECK(*lo >= 0.0f && *hi <= 1.0f);
        AUREA_CHECK(*hi - *lo > 0.2f);   // nenhum preset sai chapado
        const ImportResult r = build_terrain(s);
        AUREA_CHECK(r.ok());
        if (!r.ok()) continue;
        AUREA_CHECK(r.asset->bounds.min.y >= -1e-4f && r.asset->bounds.max.y <= s.maxHeight + 1e-3f);
        AUREA_CHECK(std::fabs(r.asset->bounds.extent().x - s.size) < 1e-3f);
        AUREA_CHECK_EQ(r.asset->meshes[0].primitives[0].vertex_count(), s.resolution * s.resolution);
        AUREA_CHECK(r.asset->materials[0].baseColorTex.valid() && r.asset->materials[0].normalTex.valid()
                    && r.asset->materials[0].metallicRoughnessTex.valid());
        AUREA_CHECK_EQ(r.asset->meshes.size(), static_cast<usize>(s.water ? 2 : 1));
        if (static_cast<TerrainPreset>(p) == TerrainPreset::Mountains) mountainsStd = stddev_m(h, s.maxHeight);
        if (static_cast<TerrainPreset>(p) == TerrainPreset::Plains) plainsStd = stddev_m(h, s.maxHeight);
        if (static_cast<TerrainPreset>(p) == TerrainPreset::Islands) {
            // Ilhas: as bordas afundam abaixo do mar.
            const u32 N = s.resolution;
            for (u32 c : {0u, N - 1, (N - 1) * N, N * N - 1}) AUREA_CHECK(h[c] < s.seaLevel);
        }
    }
    AUREA_CHECK(mountainsStd > plainsStd * 2.0f);
}

AUREA_TEST(Terrain, ErosionKeepsBoundsAndSoftensSlopes) {
    TerrainSpec s = small(TerrainPreset::Mountains, 128);
    s.hydraulic = 0; s.thermal = 0;
    const auto raw = generate_terrain_heights(s);
    // Térmica: o talude corta os degraus mais íngremes.
    s.thermal = 1; s.talus = 20;
    const auto thermal = generate_terrain_heights(s);
    std::printf("\n    maior degrau: %.4f -> %.4f (termica)", static_cast<double>(max_step(raw, 128)), static_cast<double>(max_step(thermal, 128)));
    AUREA_CHECK(max_step(thermal, 128) < max_step(raw, 128));
    // Hidráulica: cava os vales (muda o relevo) e nunca sai de 0..1.
    s.thermal = 0; s.hydraulic = 1;
    const auto hydraulic = generate_terrain_heights(s);
    s.thermal = 1;
    const auto both = generate_terrain_heights(s);
    for (const auto* h : {&thermal, &hydraulic, &both}) {
        AUREA_CHECK(std::all_of(h->begin(), h->end(), [](f32 v) { return std::isfinite(v) && v >= 0.0f && v <= 1.0f; }));
        AUREA_CHECK(*h != raw);
    }
    // As gotas levam material morro abaixo: a soma das alturas não sobe.
    f64 a = 0, b = 0;
    for (usize i = 0; i < raw.size(); ++i) { a += raw[i]; b += hydraulic[i]; }
    std::printf("\n    soma das alturas: %.1f -> %.1f (hidraulica)", a, b);
    AUREA_CHECK(b <= a + 1e-3);
}

AUREA_TEST(Terrain, RecipeRoundTripsEveryFieldDeltaMaskAndPaths) {
    TerrainSpec s = default_terrain(TerrainPreset::Canyon);
    s.blend = true;
    s.second = {TerrainNoise::Voronoi, 7.5f, 3, 0.4f, 2.5f, 77, 0.2f};
    s.blendWeight = 0.35f; s.blendMask = TerrainBlendMask::Painted; s.blendMode = TerrainBlendMode::Max;
    s.size = 24; s.resolution = 200; s.maxHeight = 6.5f; s.water = true; s.seaLevel = 0.21f;
    s.waterColor = Vec3{0.2f, 0.4f, 0.6f}; s.waterOpacity = 0.5f; s.tiling = 40; s.triplanar = false; s.textureSize = 2048;
    s.slots[2].kind = TerrainMaterialKind::Gravel; s.slots[1].tint = Vec3{0.5f, 0.25f, 0.75f};
    s.slots[0].maps[0] = "docs:projetos/terreno/grama.png";
    s.slots[3].maps[1] = "docs:projetos/terreno/areia_normal.png";
    s.heightmapPath = "docs:projetos/terreno/alturas ç.png"; s.heightmapMix = 0.4f;
    const f32 stroke[4] = {0.3f, 0.3f, 0.6f, 0.55f};
    AUREA_CHECK(terrain_sculpt(s, TerrainSculptOp::Raise, stroke, 2, 0.1f, 1.0f, 0.0f));
    AUREA_CHECK(terrain_sculpt(s, TerrainSculptOp::PaintMask, stroke, 2, 0.08f, 1.0f, 0.0f));
    const std::string a = encode_terrain(s);
    TerrainSpec d;
    AUREA_CHECK(decode_terrain(a, d));
    AUREA_CHECK_EQ(encode_terrain(d), a);
    AUREA_CHECK(d.blend && d.second.type == TerrainNoise::Voronoi && d.second.seed == 77u && d.blendMode == TerrainBlendMode::Max);
    AUREA_CHECK(d.resolution == 200u && d.textureSize == 2048u && !d.triplanar && d.water);
    AUREA_CHECK(d.slots[0].maps[0] == s.slots[0].maps[0] && d.heightmapPath == s.heightmapPath);
    AUREA_CHECK(d.delta == s.delta && d.mask == s.mask && !d.delta.empty() && !d.mask.empty());
    std::printf("\n    receita com escultura e máscara: %zu bytes", a.size());
    // Campos das pontes: ida e volta (sem caminhos, delta e máscara, que não vão no array).
    f32 f[kTerrainFields];
    terrain_to_fields(d, f);
    AUREA_CHECK(f[terrain_field::HasSculpt] == 1.0f && f[terrain_field::HasMask] == 1.0f && f[terrain_field::HasHeightmap] == 1.0f);
    AUREA_CHECK((static_cast<u32>(f[terrain_field::CustomMaps]) & 1u) && (static_cast<u32>(f[terrain_field::CustomMaps]) & (1u << 19)));
    TerrainSpec g = d;
    terrain_from_fields(f, g);
    AUREA_CHECK_EQ(encode_terrain(g), a);
    // Outros esquemas e lixo: recusados sem travar.
    TerrainSpec x;
    AUREA_CHECK(!decode_terrain("aurea-shape3d:v1;k=0;", x));
    AUREA_CHECK(!decode_terrain("aurea-terrain:", x));
    AUREA_CHECK(decode_terrain("aurea-terrain:v1;g=abc;d=!!;zz=1;", x));
    AUREA_CHECK(x.delta.empty());
}

// 1.2.0 (F8): heightmap em EXR (float): sem degraus — dois valores que o PNG16 junta
// num degrau só continuam diferentes, e a faixa do arquivo vira 0..1.
AUREA_TEST(Terrain, HeightmapExrFloatHasNoBanding) {
    constexpr u32 N = 64;
    std::vector<f32> rgb(static_cast<usize>(N) * N * 3);
    for (u32 j = 0; j < N; ++j)
        for (u32 i = 0; i < N; ++i)
            for (u32 c = 0; c < 3; ++c)   // rampa suave de 100 m a 100,0005 m (passos menores que 1/65535 da faixa)
                rgb[(static_cast<usize>(j) * N + i) * 3 + c] = 100.0f + 0.0005f * (static_cast<f32>(i) / (N - 1)) + (j == 0 && i == 0 ? -1.0f : 0.0f);
    unsigned char* mem = nullptr;
    const char* err = nullptr;
    const int n = SaveEXRToMemory(rgb.data(), static_cast<int>(N), static_cast<int>(N), 3, 0, &mem, &err);
    AUREA_CHECK(n > 0 && mem);
    if (n <= 0 || !mem) { if (err) FreeEXRErrorMessage(err); return; }
    std::vector<u8> bytes(mem, mem + n);
    std::free(mem);
    std::vector<f32> back;
    u32 side = 0;
    AUREA_CHECK(decode_terrain_heightmap(bytes, back, side));
    AUREA_CHECK_EQ(side, N);
    if (back.size() != static_cast<usize>(N) * N) return;
    AUREA_CHECK_NEAR(back[0], 0.0f, 1e-6f);   // o mínimo do arquivo
    // Na linha 1 a rampa sobe sem degraus repetidos: cada vizinho é maior que o anterior.
    u32 equal = 0;
    for (u32 i = 1; i < N; ++i) equal += back[N + i] <= back[N + i - 1];
    AUREA_CHECK_EQ(equal, 0u);
}

AUREA_TEST(Terrain, HeightmapPng16AndRaw16RoundTrip) {
    constexpr u32 N = 65;
    std::vector<f32> h(N * N);
    for (u32 j = 0; j < N; ++j)
        for (u32 i = 0; i < N; ++i) h[j * N + i] = 0.5f + 0.5f * std::sin(i * 0.21f) * std::cos(j * 0.13f);
    for (auto format : {TerrainHeightmapFormat::Png16, TerrainHeightmapFormat::Raw16}) {
        std::vector<u8> bytes;
        AUREA_CHECK(encode_terrain_heightmap(h, N, format, bytes));
        std::vector<f32> back;
        u32 side = 0;
        AUREA_CHECK(decode_terrain_heightmap(bytes, back, side));
        AUREA_CHECK_EQ(side, N);
        f32 worst = 0;
        for (usize i = 0; i < h.size() && i < back.size(); ++i) worst = std::max(worst, std::fabs(h[i] - back[i]));
        AUREA_CHECK(worst <= 1.0f / 65535.0f);
        if (format == TerrainHeightmapFormat::Png16) {
            AUREA_CHECK(bytes.size() > 8 && bytes[1] == 'P' && bytes[24] == 16);   // IHDR: 16 bits
        } else {
            AUREA_CHECK_EQ(bytes.size(), static_cast<usize>(N * N * 2));
        }
    }
    // PNG de 8 bits (cinza vindo de RGBA) também entra.
    test::Image8 img;
    img.width = img.height = 32;
    img.rgba.resize(32 * 32 * 4);
    for (u32 i = 0; i < 32 * 32; ++i) { const u8 v = static_cast<u8>(i % 32 * 8); img.rgba[i * 4] = img.rgba[i * 4 + 1] = img.rgba[i * 4 + 2] = v; img.rgba[i * 4 + 3] = 255; }
    const std::string path = temp_file("aurea_teste_terreno8.png");
    AUREA_CHECK(test::write_png(path, img));
    std::vector<f32> eight;
    u32 side = 0;
    AUREA_CHECK(load_terrain_heightmap(path, eight, side));
    AUREA_CHECK(side == 32 && std::fabs(eight[31] - 248.0f / 255.0f) < 0.01f);
    // Mapa importado vira o terreno (mistura 1): a rampa aparece na malha.
    TerrainSpec s = small(TerrainPreset::Plains, 64);
    s.heightmapPath = path; s.heightmapMix = 1; s.hydraulic = 0; s.thermal = 0; s.exponent = 1;
    const auto hh = generate_terrain_heights(s);
    AUREA_CHECK(hh[63] > hh[0] + 0.5f);
    std::error_code ec;
    std::filesystem::remove(path, ec);
}

AUREA_TEST(Terrain, SculptRaiseLowerSmoothFlattenAndMaskSurviveRegeneration) {
    TerrainSpec s = small(TerrainPreset::Hills, 96);
    const f32 c[2] = {0.5f, 0.5f};
    const f32 before = terrain_height_at(s, 0.5f, 0.5f);
    AUREA_CHECK(terrain_sculpt(s, TerrainSculptOp::Raise, c, 1, 0.1f, 1.0f, 0));
    const f32 raised = terrain_height_at(s, 0.5f, 0.5f);
    AUREA_CHECK(raised > before + 0.005f);
    // Longe do pincel nada muda.
    AUREA_CHECK(std::fabs(terrain_height_at(s, 0.05f, 0.05f) - terrain_height_at(small(TerrainPreset::Hills, 96), 0.05f, 0.05f)) < 1e-6f);
    for (int i = 0; i < 3; ++i) AUREA_CHECK(terrain_sculpt(s, TerrainSculptOp::Lower, c, 1, 0.1f, 1.0f, 0));
    AUREA_CHECK(terrain_height_at(s, 0.5f, 0.5f) < raised - 0.01f);
    // Achatar busca o alvo.
    const f32 target = 0.9f;
    const f32 d0 = std::fabs(terrain_height_at(s, 0.5f, 0.5f) - target);
    for (int i = 0; i < 6; ++i) AUREA_CHECK(terrain_sculpt(s, TerrainSculptOp::Flatten, c, 1, 0.12f, 1.0f, target));
    AUREA_CHECK(std::fabs(terrain_height_at(s, 0.5f, 0.5f) - target) < d0 * 0.5f);
    // Suavizar diminui o degrau de um pico pontudo.
    TerrainSpec spike = small(TerrainPreset::Plains, 96);
    for (int i = 0; i < 8; ++i) AUREA_CHECK(terrain_sculpt(spike, TerrainSculptOp::Raise, c, 1, 0.02f, 1.0f, 0));
    const auto sharp = generate_terrain_heights(spike);
    for (int i = 0; i < 8; ++i) AUREA_CHECK(terrain_sculpt(spike, TerrainSculptOp::Smooth, c, 1, 0.08f, 1.0f, 0));
    AUREA_CHECK(max_step(generate_terrain_heights(spike), 96) < max_step(sharp, 96));
    // Traço: pontos distantes viram toques contínuos (o meio também sobe).
    TerrainSpec line = small(TerrainPreset::Plains, 96);
    const f32 ends[4] = {0.2f, 0.5f, 0.8f, 0.5f};
    const f32 mid = terrain_height_at(line, 0.5f, 0.5f);
    AUREA_CHECK(terrain_sculpt(line, TerrainSculptOp::Raise, ends, 2, 0.05f, 1.0f, 0));
    AUREA_CHECK(terrain_height_at(line, 0.5f, 0.5f) > mid + 0.005f);
    // Regerar com outra semente mantém a escultura (delta) somada ao novo relevo.
    TerrainSpec reseeded = s;
    reseeded.noise.seed = 999;
    TerrainSpec clean = reseeded;
    clean.delta.clear();
    const f32 delta = terrain_height_at(s, 0.5f, 0.5f) - terrain_height_at([&] { TerrainSpec x = s; x.delta.clear(); return x; }(), 0.5f, 0.5f);
    AUREA_CHECK(std::fabs((terrain_height_at(reseeded, 0.5f, 0.5f) - terrain_height_at(clean, 0.5f, 0.5f)) - delta) < 1e-4f);
    // Máscara pintada: pinta e apaga; com a mistura pintada o segundo terreno só entra onde pintou.
    TerrainSpec m = small(TerrainPreset::Hills, 96);
    m.blend = true; m.blendMask = TerrainBlendMask::Painted; m.blendWeight = 1; m.second.seed = 31337; m.second.scale = 9;
    m.hydraulic = m.thermal = 0;
    const auto unpainted = generate_terrain_heights(m);
    const f32 corner[2] = {0.15f, 0.15f};
    AUREA_CHECK(terrain_sculpt(m, TerrainSculptOp::PaintMask, corner, 1, 0.1f, 1.0f, 0));
    AUREA_CHECK(!m.mask.empty());
    const auto painted = generate_terrain_heights(m);
    const u32 N = 96;
    const u32 inCorner = static_cast<u32>(0.15f * (N - 1)) * N + static_cast<u32>(0.15f * (N - 1));
    const u32 farAway = static_cast<u32>(0.85f * (N - 1)) * N + static_cast<u32>(0.85f * (N - 1));
    AUREA_CHECK(std::fabs(painted[inCorner] - unpainted[inCorner]) > 1e-3f);
    AUREA_CHECK(std::fabs(painted[farAway] - unpainted[farAway]) < 1e-6f);
    for (int i = 0; i < 6; ++i) (void)terrain_sculpt(m, TerrainSculptOp::EraseMask, corner, 1, 0.12f, 1.0f, 0);
    AUREA_CHECK(m.mask.empty());
}

// 1.1.5 (bug do dono): pôr o terreno, apagar e pôr de novo dava erro de memória —
// a malha do apagado seguia contando no espaço do 3D. Com o orçamento apertado,
// pôr/apagar várias vezes sempre funciona.
AUREA_TEST(Terrain, AddDeleteAddAgainNeverRunsOutOfMemory) {
    Engine e;
    EngineConfig ec;
    ec.workerCount = 1;
    ec.disableAutosave = true;
    ec.memoryBudgetBytes = 256ull << 20;
    AUREA_CHECK(e.initialize(ec).ok());
    AUREA_CHECK(e.new_project(320, 180, 30.0, nullptr).ok());
    for (int round = 0; round < 4; ++round) {
        const Result<u64> id = e.add_terrain(static_cast<u32>(TerrainPreset::Mountains), "Terreno");
        AUREA_CHECK(id.ok());
        if (!id.ok()) break;
        Command del;
        del.type = CommandType::LayerDelete;
        del.layer_ref.layer = LayerId::unpack(*id);
        AUREA_CHECK(e.apply_command(del).ok());
    }
    const Result<u64> last = e.add_terrain(static_cast<u32>(TerrainPreset::Islands), "Terreno");
    AUREA_CHECK(last.ok());
    e.shutdown();
}

AUREA_TEST(Terrain, EngineGestureIsOneUndoAndReopenRebuilds) {
    Engine e;
    EngineConfig ec;
    ec.workerCount = 1;
    ec.disableAutosave = true;
    AUREA_CHECK(e.initialize(ec).ok());
    AUREA_CHECK(e.new_project(320, 180, 30.0, nullptr).ok());
    const Result<u64> id = e.add_terrain(static_cast<u32>(TerrainPreset::Islands), "Terreno");
    AUREA_CHECK(id.ok());
    if (!id.ok()) { e.shutdown(); return; }
    TerrainSpec spec;
    AUREA_CHECK(e.query_terrain(*id, spec));
    AUREA_CHECK(spec.preset == TerrainPreset::Islands && spec.water);
    AUREA_CHECK(spec.resolution <= e.terrain_max_resolution());
    auto model = [&] {
        Composition* c = e.project()->timeline().composition(e.project()->timeline().current());
        const Layer* l = c ? c->layer(LayerId::unpack(*id)) : nullptr;
        return l ? e.model_asset(l->model.scene.pack()) : nullptr;
    };
    AUREA_CHECK(model() && model()->materials.size() == 2 && model()->sourceName == "terrain");
    // Forma 3D/Imagem 3D não são terreno, e o terreno não vira "modelo importado".
    TerrainSpec none;
    const Result<u64> cube = e.add_shape3d(0, "Cubo");
    AUREA_CHECK(cube.ok() && !e.query_terrain(*cube, none));
    AUREA_CHECK(e.model_folder(*id).empty());

    // Um preset troca a geração e mantém o tamanho.
    spec.size = 14;
    AUREA_CHECK(e.set_terrain(*id, spec).ok());
    AUREA_CHECK(e.apply_terrain_preset(*id, static_cast<u32>(TerrainPreset::Mountains)).ok());
    AUREA_CHECK(e.query_terrain(*id, spec));
    AUREA_CHECK(spec.preset == TerrainPreset::Mountains && std::fabs(spec.size - 14.0f) < 1e-4f && !spec.water);

    // Pincelada: começo, arrasto, fim = UM passo de desfazer e um asset só.
    const usize assetsBefore = [&] { usize n = 0; e.project()->for_each_asset([&](AssetId, const Asset&) { ++n; }); return n; }();
    const f32 p0[2] = {0.4f, 0.4f}, p1[4] = {0.45f, 0.42f, 0.5f, 0.45f}, p2[2] = {0.55f, 0.5f};
    AUREA_CHECK(e.terrain_sculpt(*id, static_cast<u32>(TerrainSculptOp::Raise), p0, 1, 0.1f, 1.0f, 0).ok());
    AUREA_CHECK(e.terrain_sculpt(*id, static_cast<u32>(TerrainSculptOp::Raise), p1, 2, 0.1f, 1.0f, 1).ok());
    AUREA_CHECK(e.terrain_sculpt(*id, static_cast<u32>(TerrainSculptOp::Raise), p2, 1, 0.1f, 1.0f, 2).ok());
    const usize assetsAfter = [&] { usize n = 0; e.project()->for_each_asset([&](AssetId, const Asset&) { ++n; }); return n; }();
    AUREA_CHECK_EQ(assetsAfter, assetsBefore + 1);
    AUREA_CHECK(e.query_terrain(*id, spec) && !spec.delta.empty());
    Command undo;
    undo.type = CommandType::Undo;
    AUREA_CHECK(e.apply_command(undo).ok());
    AUREA_CHECK(e.query_terrain(*id, spec) && spec.delta.empty() && spec.preset == TerrainPreset::Mountains);
    Command redo;
    redo.type = CommandType::Redo;
    AUREA_CHECK(e.apply_command(redo).ok());
    AUREA_CHECK(e.query_terrain(*id, spec) && !spec.delta.empty());

    // Mapa de altura: exportar PNG e RAW, reimportar o PNG.
    const std::string png = temp_file("aurea_teste_terreno.png"), raw = temp_file("aurea_teste_terreno.raw");
    AUREA_CHECK(e.export_terrain_heightmap(*id, png.c_str(), 0).ok());
    AUREA_CHECK(e.export_terrain_heightmap(*id, raw.c_str(), 1).ok());
    std::vector<f32> back;
    u32 side = 0;
    AUREA_CHECK(load_terrain_heightmap(png, back, side) && side == spec.resolution);
    AUREA_CHECK(load_terrain_heightmap(raw, back, side) && side == spec.resolution);
    AUREA_CHECK(e.set_terrain_heightmap(*id, png.c_str()).ok());
    AUREA_CHECK(e.query_terrain(*id, spec) && !spec.heightmapPath.empty());
    AUREA_CHECK(e.set_terrain_heightmap(*id, "nao-existe.png").code() == Errc::UnsupportedFormat);
    const std::vector<u8> preview = e.terrain_preview(*id, 64);
    AUREA_CHECK_EQ(preview.size(), static_cast<usize>(64 * 64 * 4));

    // Salvar e reabrir: a receita volta igual e a malha é refeita.
    const std::string saved = encode_terrain(spec);
    const std::string path = temp_file("aurea_teste_terreno.aurea");
    AUREA_CHECK(e.save_project(path.c_str()).ok());
    AUREA_CHECK(e.load_project(path.c_str()).ok());
    TerrainSpec reopened;
    AUREA_CHECK(e.query_terrain(*id, reopened));
    AUREA_CHECK_EQ(encode_terrain(reopened), saved);
    AUREA_CHECK(model() != nullptr && model()->sourceName == "terrain");
    // Limpar a escultura e o mapa importado.
    AUREA_CHECK(e.reset_terrain(*id, 0).ok() && e.reset_terrain(*id, 2).ok());
    AUREA_CHECK(e.query_terrain(*id, spec) && spec.delta.empty() && spec.heightmapPath.empty());
    e.shutdown();
    std::error_code fec;
    std::filesystem::remove(png, fec);
    std::filesystem::remove(raw, fec);
}

// =============================================================================
// 1.2.0 (bloco B): superfície, neve, água e pintura de materiais
// =============================================================================
namespace aurea::scene3d::legacy_terrain_v1 {
// legacy/terrain_v1_reference.cpp: o Terrain.cpp de antes do bloco B.
ImportResult build_terrain(const TerrainSpec& spec, const TerrainPathResolver& resolve, u32 maxTextureSize, u64 memoryBudget,
                           const SceneAsset* reuseTextures);
std::vector<u8> terrain_preview(const TerrainSpec& spec, u32 size, const TerrainPathResolver& resolve);
std::string encode_terrain(const TerrainSpec& spec);
} // namespace aurea::scene3d::legacy_terrain_v1

namespace {

bool same_bytes(const void* a, const void* b, usize n) { return n == 0 || std::memcmp(a, b, n) == 0; }

template <class T>
bool same_vec(const std::vector<T>& a, const std::vector<T>& b) {
    return a.size() == b.size() && same_bytes(a.data(), b.data(), a.size() * sizeof(T));
}

/// Malha, materiais e texturas iguais byte a byte.
bool same_asset(const SceneAsset& a, const SceneAsset& b) {
    if (a.meshes.size() != b.meshes.size() || a.images.size() != b.images.size() || a.materials.size() != b.materials.size()
        || a.nodes.size() != b.nodes.size() || a.animations.size() != b.animations.size() || a.samplers.size() != b.samplers.size())
        return false;
    for (usize m = 0; m < a.meshes.size(); ++m) {
        if (a.meshes[m].primitives.size() != b.meshes[m].primitives.size()) return false;
        for (usize p = 0; p < a.meshes[m].primitives.size(); ++p) {
            const Primitive& x = a.meshes[m].primitives[p];
            const Primitive& y = b.meshes[m].primitives[p];
            if (!same_vec(x.positions, y.positions) || !same_vec(x.normals, y.normals) || !same_vec(x.uv0, y.uv0)
                || !same_vec(x.tangents, y.tangents) || !same_vec(x.indices, y.indices) || x.material != y.material
                || x.morphTargets.size() != y.morphTargets.size())
                return false;
        }
    }
    for (usize i = 0; i < a.images.size(); ++i)
        if (a.images[i].width != b.images[i].width || !same_vec(a.images[i].pixels(), b.images[i].pixels())) return false;
    for (usize i = 0; i < a.materials.size(); ++i) {
        const Material& x = a.materials[i];
        const Material& y = b.materials[i];
        if (x.alphaMode != y.alphaMode || x.roughness != y.roughness || x.baseColor.w != y.baseColor.w || x.baseColor.x != y.baseColor.x)
            return false;
    }
    return true;
}

std::shared_ptr<const SceneAsset> built(const TerrainSpec& s, u64 budget = 256ull << 20) {
    ImportResult r = build_terrain(s, {}, 2048, budget);
    return r.ok() ? std::shared_ptr<const SceneAsset>(std::move(r.asset)) : nullptr;
}

const std::vector<u8>& image_of(const SceneAsset& a, const TextureRef& t) { return a.images[static_cast<usize>(t.image)].pixels(); }

/// Diferença média (0..255) entre duas imagens do mesmo tamanho.
f64 mean_diff(const std::vector<u8>& a, const std::vector<u8>& b) {
    if (a.size() != b.size() || a.empty()) return 255.0;
    u64 sum = 0;
    for (usize i = 0; i < a.size(); ++i) sum += static_cast<u64>(std::abs(int(a[i]) - int(b[i])));
    return static_cast<f64>(sum) / static_cast<f64>(a.size());
}

f32 max_height_m(const SceneAsset& a) {
    f32 m = -1e9f;
    for (const Vec3& p : a.meshes[0].primitives[0].positions) m = std::max(m, p.y);
    return m;
}

} // namespace

// Projeto antigo: a receita de antes decodifica com tudo novo DESLIGADO, volta
// igual, e a malha, as texturas e a prévia saem idênticas byte a byte ao motor
// de antes do bloco B (a cópia de referência).
AUREA_TEST(Terrain, LegacyRecipeIsByteIdentical) {
    std::vector<TerrainSpec> cases;
    cases.push_back(small(TerrainPreset::Mountains, 80));
    cases.push_back(small(TerrainPreset::Islands, 72));   // água antiga (plano)
    {
        TerrainSpec c = small(TerrainPreset::Canyon, 64);
        c.triplanar = false;
        c.blend = true; c.blendMask = TerrainBlendMask::Painted;
        const f32 stroke[4] = {0.3f, 0.3f, 0.6f, 0.55f};
        AUREA_CHECK(terrain_sculpt(c, TerrainSculptOp::Raise, stroke, 2, 0.1f, 1.0f, 0.0f));
        AUREA_CHECK(terrain_sculpt(c, TerrainSculptOp::PaintMask, stroke, 2, 0.08f, 1.0f, 0.0f));
        cases.push_back(c);
    }
    {
        TerrainSpec d = small(TerrainPreset::Dunes, 64);
        d.water = true; d.waterOpacity = 1.0f; d.snowLine = 0.5f;
        cases.push_back(d);
    }
    for (const TerrainSpec& spec : cases) {
        const std::string old = legacy_terrain_v1::encode_terrain(spec);
        AUREA_CHECK_EQ(encode_terrain(spec), old);
        TerrainSpec reopened;
        AUREA_CHECK(decode_terrain(old, reopened));
        // Tudo que é novo começa desligado.
        AUREA_CHECK(reopened.displacement == 0.0f && reopened.antiTiling == 0.0f && reopened.detailNormal == 0.0f);
        AUREA_CHECK(reopened.snow == 0.0f && reopened.waterType == TerrainWaterType::Simple);
        for (const auto& layer : reopened.paint) AUREA_CHECK(layer.empty());
        AUREA_CHECK_EQ(encode_terrain(reopened), old);
        ImportResult a = legacy_terrain_v1::build_terrain(reopened, {}, 2048, 256ull << 20, nullptr);
        ImportResult b = build_terrain(reopened, {}, 2048, 256ull << 20);
        AUREA_CHECK(a.ok() && b.ok());
        if (a.ok() && b.ok()) AUREA_CHECK(same_asset(*a.asset, *b.asset));
        AUREA_CHECK(legacy_terrain_v1::terrain_preview(reopened, 64, {}) == terrain_preview(reopened, 64));
        // Arrasto do pincel (texturas reaproveitadas): o mesmo.
        if (a.ok() && b.ok()) {
            ImportResult ra = legacy_terrain_v1::build_terrain(reopened, {}, 2048, 256ull << 20, a.asset.get());
            ImportResult rb = build_terrain(reopened, {}, 2048, 256ull << 20, b.asset.get());
            AUREA_CHECK(ra.ok() && rb.ok() && same_asset(*ra.asset, *rb.asset));
        }
    }
    // Campos novos mexidos mas DESLIGADOS (neve 0, água sem tipo, sem tinta) não mudam nada.
    TerrainSpec base = small(TerrainPreset::Islands, 64);
    TerrainSpec off = base;
    off.snowDepth = 3.0f; off.snowDrift = 1.0f; off.snowMelt = 1.0f; off.windStrength = 1.0f; off.windDir = 200.0f;
    off.waveHeight = 2.0f; off.foam = 1.0f; off.caustics = 1.0f; off.wetShore = 0.0f;
    off.paintMaskBy[1] = TerrainPaintMask::Slope; off.paintMin[1] = 0.3f;
    off.surfaceQuality = 2;
    const auto x = built(base), y = built(off);
    AUREA_CHECK(x && y && same_asset(*x, *y));
}

AUREA_TEST(Terrain, SurfaceDisplacementAntiTilingAndDetailNormal) {
    TerrainSpec base = small(TerrainPreset::Mountains, 64);
    base.textureSize = 512;
    const auto ref = built(base);
    AUREA_CHECK(ref != nullptr);
    if (!ref) return;
    const usize N2 = static_cast<usize>(64) * 64;
    AUREA_CHECK_EQ(ref->meshes[0].primitives[0].positions.size(), N2);
    // F3.1 deslocamento: Média = malha de detalhe (2N−1)², relevo do material de verdade.
    TerrainSpec d = base;
    d.displacement = 0.4f;   // força 40%
    const f32 amp = terrain_displacement_meters(d);
    // A força vira metros pelo ladrilho do material e pela altura (o padrão estraçalhava).
    AUREA_CHECK(amp > 0.0f && amp <= 0.4f * 0.5f * d.size / d.tiling + 1e-6f && amp <= 0.4f * 0.25f * d.maxHeight + 1e-6f);
    TerrainSpec full = d;
    full.displacement = 5.0f;   // fora da faixa: 100%
    AUREA_CHECK(std::fabs(terrain_displacement_meters(full) - amp / 0.4f) < 1e-5f);
    TerrainSpec wide = d;
    wide.size = 100.0f; wide.maxHeight = 40.0f;   // terreno grande: o relevo cresce junto
    AUREA_CHECK(terrain_displacement_meters(wide) > amp * 5.0f);
    const auto disp = built(d);
    AUREA_CHECK(disp && disp->meshes[0].primitives[0].positions.size() == static_cast<usize>(127) * 127);
    // Baixa (aparelho fraco): a própria grade, ainda deslocada.
    d.surfaceQuality = 0;
    const auto low = built(d);
    AUREA_CHECK(low && low->meshes[0].primitives[0].positions.size() == N2);
    if (low) {
        f32 moved = 0.0f;
        const auto& p0 = ref->meshes[0].primitives[0].positions;
        const auto& p1 = low->meshes[0].primitives[0].positions;
        for (usize i = 0; i < N2; ++i) moved = std::max(moved, (p1[i] - p0[i]).length());
        std::printf("\n    deslocamento 40%% (%.3f m): maior deslocamento %.3f m", static_cast<double>(amp), static_cast<double>(moved));
        AUREA_CHECK(moved > 0.1f * amp && moved <= amp * 1.05f + 1e-4f);
    }
    // Sem espaço: a malha de detalhe cai para a grade em vez de falhar (fallback).
    TerrainSpec big = d;
    big.resolution = 256;
    big.surfaceQuality = 2;   // Alta: 511² vértices se couber
    const auto tight = built(big, 64ull << 20);
    AUREA_CHECK(tight != nullptr);
    if (tight) {
        const usize verts = tight->meshes[0].primitives[0].positions.size();
        std::printf("\n    pouca memória: malha de detalhe %zu vértices (cabia 511²)", verts);
        AUREA_CHECK(verts < static_cast<usize>(511) * 511 && verts >= static_cast<usize>(256) * 256);
    }
    // F3.2 anti-repetição: a cor muda (e o normal não some).
    TerrainSpec at = base;
    at.antiTiling = 1.0f;
    const auto anti = built(at);
    AUREA_CHECK(anti != nullptr);
    if (anti) {
        const f64 diff = mean_diff(image_of(*ref, ref->materials[0].baseColorTex), image_of(*anti, anti->materials[0].baseColorTex));
        std::printf("\n    anti-repetição: cor muda %.2f em média", diff);
        AUREA_CHECK(diff > 1.0);
    }
    // F3.3 normal de detalhe: o normal muda, a cor não.
    TerrainSpec dn = base;
    dn.detailNormal = 1.0f;
    const auto det = built(dn);
    AUREA_CHECK(det != nullptr);
    if (det) {
        AUREA_CHECK(mean_diff(image_of(*ref, ref->materials[0].normalTex), image_of(*det, det->materials[0].normalTex)) > 0.5);
        AUREA_CHECK(image_of(*ref, ref->materials[0].baseColorTex) == image_of(*det, det->materials[0].baseColorTex));
    }
    // F3.4 triplanar: a chave continua mudando as encostas.
    TerrainSpec tp = base;
    tp.triplanar = false;
    const auto flat = built(tp);
    AUREA_CHECK(flat && image_of(*ref, ref->materials[0].baseColorTex) != image_of(*flat, flat->materials[0].baseColorTex));
}

AUREA_TEST(Terrain, SnowCoversFlatsSlidesOffSlopesAndHasDepth) {
    TerrainSpec base = small(TerrainPreset::Mountains, 64);
    base.snowLine = 1.2f;   // sem o "pico" automático: só a camada nova
    const auto ref = built(base);
    TerrainSpec s = base;
    s.snow = 0.8f;
    s.snowDepth = 0.3f;
    const auto snow = built(s);
    AUREA_CHECK(ref && snow);
    if (!ref || !snow) return;
    // Mais clara (neve) e mais alta (espessura).
    auto mean_lum = [](const std::vector<u8>& px) { f64 t = 0; for (usize i = 0; i < px.size(); i += 4) t += px[i] + px[i + 1] + px[i + 2]; return t / (px.size() / 4 * 3); };
    const f64 l0 = mean_lum(image_of(*ref, ref->materials[0].baseColorTex)), l1 = mean_lum(image_of(*snow, snow->materials[0].baseColorTex));
    std::printf("\n    neve: brilho médio %.1f → %.1f; topo %.2f → %.2f m", l0, l1, static_cast<double>(max_height_m(*ref)),
                static_cast<double>(max_height_m(*snow)));
    AUREA_CHECK(l1 > l0 + 10.0);
    AUREA_CHECK(max_height_m(*snow) > max_height_m(*ref) + 0.05f);
    // Escorrega: inclinação limite baixa = menos neve.
    TerrainSpec steep = s;
    steep.snowSlope = 12.0f;
    const auto slid = built(steep);
    AUREA_CHECK(slid && mean_lum(image_of(*slid, slid->materials[0].baseColorTex)) < l1 - 3.0);
    // Vento, derretimento, cintilação e subsuperfície: cada um muda o resultado.
    for (int k = 0; k < 4; ++k) {
        TerrainSpec v = s;
        if (k == 0) { v.snowDrift = 1.0f; v.windStrength = 1.0f; }
        if (k == 1) v.snowMelt = 1.0f;
        if (k == 2) v.snowSparkle = 1.0f;
        if (k == 3) v.snowSubsurface = 1.0f;
        const auto o = built(v);
        AUREA_CHECK(o != nullptr);
        if (!o) continue;
        const bool colorChanged = image_of(*o, o->materials[0].baseColorTex) != image_of(*snow, snow->materials[0].baseColorTex);
        const bool ormChanged = image_of(*o, o->materials[0].metallicRoughnessTex) != image_of(*snow, snow->materials[0].metallicRoughnessTex);
        AUREA_CHECK(colorChanged || ormChanged);
    }
}

AUREA_TEST(Terrain, WaterTypesAnimateCutTheTerrainAndColorByDepth) {
    TerrainSpec base = small(TerrainPreset::Islands, 72);
    const auto legacy = built(base);
    AUREA_CHECK(legacy && legacy->materials.size() == 2 && legacy->animations.empty());
    std::vector<std::vector<u8>> colors;
    for (u32 t = 1; t < kTerrainWaterTypeCount; ++t) {
        TerrainSpec w = base;
        w.waterType = static_cast<TerrainWaterType>(t);
        w.waterColor = terrain_water_type_color(w.waterType);
        w.windStrength = 0.8f;
        const auto a = built(w);
        AUREA_CHECK(a != nullptr);
        if (!a) continue;
        // Malha própria com ondas por morph + o clipe "Ondas" (exceto o pântano quase parado).
        const Mesh* water = nullptr;
        for (const auto& m : a->meshes) if (m.name == "water") water = &m;
        AUREA_CHECK(water != nullptr);
        if (!water) continue;
        const Primitive& wp = water->primitives[0];
        // Corta o terreno: menos triângulos que a grade inteira (onde a ilha está bem acima).
        const usize full = static_cast<usize>(95) * 95 * 6;
        AUREA_CHECK(wp.indices.size() < full && !wp.indices.empty());
        if (w.waterType != TerrainWaterType::Swamp) {
            AUREA_CHECK(!wp.morphTargets.empty() && a->animations.size() == 1);
            if (!a->animations.empty()) {
                const auto& anim = a->animations[0];
                AUREA_CHECK(anim.duration > 0.5f && anim.channels.size() == 1 && anim.channels[0].path == AnimPath::Weights);
                // Repete sem emenda: os pesos do fim = os do começo.
                const auto& smp = anim.samplers[0];
                const usize n = smp.components;
                for (usize c = 0; c < n; ++c) AUREA_CHECK(std::fabs(smp.values[c] - smp.values[smp.values.size() - n + c]) < 1e-3f);
            }
        }
        const Material& m = a->materials[static_cast<usize>(wp.material)];
        AUREA_CHECK(m.alphaMode == AlphaMode::Blend && m.baseColorTex.valid() && m.normalTex.valid() && m.normalTex.scale.x > 1.0f);
        const auto& px = image_of(*a, m.baseColorTex);
        colors.push_back(px);
        // Cor e transparência pela profundidade: o raso (perto da ilha) mais transparente que o fundo.
        const u32 T = a->images[static_cast<usize>(m.baseColorTex.image)].width;
        u32 minA = 255, maxA = 0;
        for (usize i = 3; i < px.size(); i += 4) if (px[i] > 0) { minA = std::min<u32>(minA, px[i]); maxA = std::max<u32>(maxA, px[i]); }
        AUREA_CHECK(maxA > minA + 40);
        (void)T;
        if (w.waterType == TerrainWaterType::Waterfall) {
            bool hasFall = false;
            for (const auto& mm : a->meshes) hasFall = hasFall || mm.name == "waterfall";
            std::printf("\n    cachoeira: %s", hasFall ? "cortina + névoa" : "sem queda na margem (só rio)");
        }
    }
    // Cada tipo com a própria cara.
    for (usize i = 1; i < colors.size(); ++i) AUREA_CHECK(colors[i] != colors[0]);
    // Fundo: cáusticas, névoa submersa e areia molhada mudam o assado do terreno.
    TerrainSpec ocean = base;
    ocean.waterType = TerrainWaterType::Ocean;
    ocean.caustics = 0.0f; ocean.wetShore = 0.0f;
    const auto plain = built(ocean);
    ocean.caustics = 1.0f;
    const auto caustic = built(ocean);
    ocean.caustics = 0.0f; ocean.wetShore = 1.0f;
    const auto wet = built(ocean);
    AUREA_CHECK(plain && caustic && wet);
    if (plain && caustic && wet) {
        AUREA_CHECK(image_of(*plain, plain->materials[0].baseColorTex) != image_of(*caustic, caustic->materials[0].baseColorTex));
        AUREA_CHECK(image_of(*plain, plain->materials[0].baseColorTex) != image_of(*wet, wet->materials[0].baseColorTex));
    }
    // Vento mais forte: ondas maiores.
    TerrainSpec calm = base, storm = base;
    calm.waterType = storm.waterType = TerrainWaterType::Ocean;
    calm.windStrength = 0.0f; storm.windStrength = 1.0f;
    const auto c0 = built(calm), c1 = built(storm);
    auto amp = [](const SceneAsset& a) {
        f32 m = 0;
        for (const auto& mesh : a.meshes) if (mesh.name == "water")
            for (const auto& t : mesh.primitives[0].morphTargets) for (const Vec3& p : t.positions) m = std::max(m, std::fabs(p.y));
        return m;
    };
    AUREA_CHECK(c0 && c1 && amp(*c1) > amp(*c0) * 1.5f);
}

AUREA_TEST(Terrain, PaintLayersWithBrushAndMasks) {
    TerrainSpec s = small(TerrainPreset::Plains, 64);
    const auto ref = built(s);
    // Pinta rocha (camada 1) no meio, borda suave.
    const f32 stroke[4] = {0.4f, 0.5f, 0.6f, 0.5f};
    AUREA_CHECK(terrain_paint(s, 1, false, stroke, 2, 0.12f, 1.0f, 0.5f));
    AUREA_CHECK(!s.paint[1].empty() && s.paint[0].empty());
    const auto painted = built(s);
    AUREA_CHECK(ref && painted);
    if (!ref || !painted) return;
    const auto& a = image_of(*ref, ref->materials[0].baseColorTex);
    const auto& b = image_of(*painted, painted->materials[0].baseColorTex);
    const u32 T = ref->images[0].width;
    auto px_diff = [&](f32 u, f32 v) {
        const usize k = (static_cast<usize>(v * T) * T + static_cast<usize>(u * T)) * 4;
        return std::abs(int(a[k]) - int(b[k])) + std::abs(int(a[k + 1]) - int(b[k + 1])) + std::abs(int(a[k + 2]) - int(b[k + 2]));
    };
    std::printf("\n    pintura: centro muda %d, canto %d", px_diff(0.5f, 0.5f), px_diff(0.05f, 0.05f));
    AUREA_CHECK(px_diff(0.5f, 0.5f) > 20 && px_diff(0.05f, 0.05f) == 0);
    // Suavidade: borda dura enche mais perto do raio que a suave.
    TerrainSpec hard = small(TerrainPreset::Plains, 64), soft = hard;
    const f32 dot[2] = {0.5f, 0.5f};
    AUREA_CHECK(terrain_paint(hard, 2, false, dot, 1, 0.1f, 1.0f, 0.0f));
    AUREA_CHECK(terrain_paint(soft, 2, false, dot, 1, 0.1f, 1.0f, 1.0f));
    const usize edge = static_cast<usize>(128) * kTerrainPaintSize + 128 + 21;   // ~0,08 do centro
    AUREA_CHECK(hard.paint[2][edge] > soft.paint[2][edge]);
    // Máscara por altura acima de tudo: a tinta não aparece.
    TerrainSpec masked = s;
    masked.paintMaskBy[1] = TerrainPaintMask::Height;
    masked.paintMin[1] = 0.98f;
    const auto hidden = built(masked);
    AUREA_CHECK(hidden && mean_diff(image_of(*hidden, hidden->materials[0].baseColorTex), a) < mean_diff(b, a) * 0.5);
    // Pintar a camada de baixo tira a tinta da de cima no mesmo lugar; apagar limpa.
    AUREA_CHECK(terrain_paint(s, 0, false, stroke, 2, 0.12f, 1.0f, 0.5f));
    AUREA_CHECK(s.paint[1].empty() || s.paint[1][static_cast<usize>(128) * kTerrainPaintSize + 128] < 40);
    AUREA_CHECK(terrain_paint(s, 0, true, stroke, 2, 0.3f, 1.0f, 0.0f));
    AUREA_CHECK(terrain_paint(s, 0, true, stroke, 2, 0.3f, 1.0f, 0.0f) || s.paint[0].empty());
}

AUREA_TEST(Terrain, BlockBRecipeAndBridgeRoundTrip) {
    TerrainSpec s = small(TerrainPreset::Islands, 96);
    s.surfaceQuality = 2; s.displacement = 0.25f; s.antiTiling = 0.7f; s.detailNormal = 0.4f;
    s.snow = 0.6f; s.snowDepth = 0.4f; s.snowSlope = 33.0f; s.snowDrift = 0.5f; s.snowMelt = 0.2f; s.snowSparkle = 0.9f;
    s.snowSubsurface = 0.1f; s.windDir = 270.0f; s.windStrength = 0.9f;
    s.waterType = TerrainWaterType::River; s.waveHeight = 1.5f; s.waterClarity = 0.2f; s.foam = 0.8f; s.caustics = 0.3f;
    s.wetShore = 0.7f; s.flowSpeed = 0.9f;
    s.paintMaskBy[2] = TerrainPaintMask::Curvature; s.paintMin[2] = 0.2f; s.paintMax[2] = 0.7f;
    const f32 stroke[4] = {0.2f, 0.2f, 0.7f, 0.6f};
    AUREA_CHECK(terrain_paint(s, 2, false, stroke, 2, 0.1f, 0.8f, 0.3f));
    AUREA_CHECK(terrain_paint(s, 3, false, stroke, 2, 0.05f, 0.5f, 1.0f));
    const std::string a = encode_terrain(s);
    TerrainSpec d;
    AUREA_CHECK(decode_terrain(a, d));
    AUREA_CHECK_EQ(encode_terrain(d), a);
    AUREA_CHECK(d.waterType == TerrainWaterType::River && d.surfaceQuality == 2u && d.paintMaskBy[2] == TerrainPaintMask::Curvature);
    AUREA_CHECK(d.paint[2] == s.paint[2] && d.paint[3] == s.paint[3] && !d.paint[2].empty());
    std::printf("\n    receita com tudo do bloco B: %zu bytes", a.size());
    f32 f[kTerrainFields];
    terrain_to_fields(d, f);
    AUREA_CHECK(static_cast<u32>(f[terrain_field::HasPaint]) == ((1u << 2) | (1u << 3)));
    TerrainSpec g = d;
    terrain_from_fields(f, g);
    AUREA_CHECK_EQ(encode_terrain(g), a);
    // Trocar o tipo pela ponte leva a cor sugerida; mudar cor e tipo juntos mantém a cor escolhida.
    f[terrain_field::WaterType] = static_cast<f32>(TerrainWaterType::Swamp);
    terrain_from_fields(f, g);
    const Vec3 swamp = terrain_water_type_color(TerrainWaterType::Swamp);
    AUREA_CHECK(std::fabs(g.waterColor.x - swamp.x) < 1e-4f && std::fabs(g.waterColor.z - swamp.z) < 1e-4f);
    terrain_to_fields(g, f);
    f[terrain_field::WaterType] = static_cast<f32>(TerrainWaterType::Ocean);
    f[terrain_field::WaterR] = 0.9f;
    terrain_from_fields(f, g);
    AUREA_CHECK(std::fabs(g.waterColor.x - 0.9f) < 1e-4f && g.waterType == TerrainWaterType::Ocean);
    // Lixo: volta ao padrão sem travar.
    TerrainSpec x;
    AUREA_CHECK(decode_terrain(a + "sf=9/nan/-3/7;wt=99/1/1/1/1/1/1;pl1=!!;pm0=8/2/-1;", x));
    AUREA_CHECK(x.surfaceQuality <= 2u && x.waterType == TerrainWaterType::Simple && x.paintMaskBy[0] == TerrainPaintMask::None);
}

AUREA_TEST(Terrain, EnginePaintStrokeIsOneUndoAndWaterClipFollowsType) {
    Engine e;
    EngineConfig ec;
    ec.workerCount = 1;
    ec.disableAutosave = true;
    AUREA_CHECK(e.initialize(ec).ok());
    AUREA_CHECK(e.new_project(320, 180, 30.0, nullptr).ok());
    const Result<u64> id = e.add_terrain(static_cast<u32>(TerrainPreset::Islands), "Terreno");
    AUREA_CHECK(id.ok());
    if (!id.ok()) { e.shutdown(); return; }
    auto layer = [&]() -> const Layer* {
        Composition* c = e.project()->timeline().composition(e.project()->timeline().current());
        return c ? c->layer(LayerId::unpack(*id)) : nullptr;
    };
    AUREA_CHECK(layer() && layer()->model.animationClip == -1);
    TerrainSpec spec;
    AUREA_CHECK(e.query_terrain(*id, spec));
    spec.resolution = 96; spec.textureSize = 512;
    AUREA_CHECK(e.set_terrain(*id, spec).ok());
    // Pincelada de pintura: começo, arrasto (assado rascunho), fim = um passo de desfazer.
    const f32 p0[2] = {0.4f, 0.4f}, p1[4] = {0.45f, 0.42f, 0.5f, 0.45f}, p2[2] = {0.55f, 0.5f};
    AUREA_CHECK(e.terrain_paint(*id, 1, false, p0, 1, 0.1f, 1.0f, 0.5f, 0).ok());
    AUREA_CHECK(e.terrain_paint(*id, 1, false, p1, 2, 0.1f, 1.0f, 0.5f, 1).ok());
    AUREA_CHECK(e.terrain_paint(*id, 1, false, p2, 1, 0.1f, 1.0f, 0.5f, 2).ok());
    AUREA_CHECK(e.query_terrain(*id, spec) && !spec.paint[1].empty());
    {
        const auto m = e.model_asset(layer()->model.scene.pack());
        AUREA_CHECK(m && m->images[0].width == 512u);   // o fim assou no tamanho da receita
    }
    Command undo;
    undo.type = CommandType::Undo;
    AUREA_CHECK(e.apply_command(undo).ok());
    AUREA_CHECK(e.query_terrain(*id, spec) && spec.paint[1].empty());
    Command redo;
    redo.type = CommandType::Redo;
    AUREA_CHECK(e.apply_command(redo).ok());
    AUREA_CHECK(e.query_terrain(*id, spec) && !spec.paint[1].empty());
    AUREA_CHECK(e.reset_terrain(*id, 4).ok() && e.query_terrain(*id, spec) && spec.paint[1].empty());
    // Oceano: o clipe "Ondas" toca; voltar ao Simples tira.
    spec.waterType = TerrainWaterType::Ocean;
    AUREA_CHECK(e.set_terrain(*id, spec).ok());
    AUREA_CHECK(layer() && layer()->model.animationClip == 0);
    spec.waterType = TerrainWaterType::Simple;
    AUREA_CHECK(e.set_terrain(*id, spec).ok());
    AUREA_CHECK(layer() && layer()->model.animationClip == -1);
    e.shutdown();
}

#if defined(AUREA_TEST_VULKAN)
namespace {
bool terrain_wait_export(Engine& e) {
    for (int i = 0; i < 120000; ++i) {
        if (e.export_progress().finished) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return false;
}
} // namespace

AUREA_TEST(Gpu, TerrainRendersInPreviewAndImageExport) {
    Engine e;
    EngineConfig ec;
    ec.backend = new vk::Backend();
    ec.backendConfig.enableValidation = false;
    ec.disableAutosave = true;
    ec.workerCount = 2;
    if (!e.initialize(ec).ok()) { std::printf("(sem GPU Vulkan: pulado) "); return; }
    AUREA_CHECK(e.new_project(320, 180, 30.0, nullptr).ok());
    test::Image8 empty;
    AUREA_CHECK(e.capture_frame_rgba(320, empty.rgba, empty.width, empty.height).ok());
    const Result<u64> id = e.add_terrain(static_cast<u32>(TerrainPreset::Islands), "Terreno");
    AUREA_CHECK(id.ok());
    if (!id.ok()) { e.shutdown(); return; }
    test::Image8 shot;
    AUREA_CHECK(e.capture_frame_rgba(320, shot.rgba, shot.width, shot.height).ok());
    const std::string out = temp_file("aurea_teste_terreno_previa.png");
    (void)test::write_png(out, shot);
    // O terreno inclinado aparece: muitos pixels mudam, acima E abaixo do centro.
    auto changed = [&](u32 y0, u32 y1) {
        u32 n = 0;
        for (u32 y = y0; y < y1 && y < shot.height; ++y)
            for (u32 x = 0; x < shot.width; ++x) {
                const usize k = (static_cast<usize>(y) * shot.width + x) * 4;
                if (k + 2 < empty.rgba.size() && std::abs(int(shot.rgba[k]) - int(empty.rgba[k])) + std::abs(int(shot.rgba[k + 1]) - int(empty.rgba[k + 1]))
                    + std::abs(int(shot.rgba[k + 2]) - int(empty.rgba[k + 2])) > 30) ++n;
            }
        return n;
    };
    const u32 upper = changed(0, shot.height / 2), lower = changed(shot.height / 2, shot.height);
    std::printf("\n    prévia em %s: %u px acima, %u abaixo do meio", out.c_str(), upper, lower);
    AUREA_CHECK(upper > shot.width * 4 && lower > shot.width * 4);
    // Export como imagem (renderer offline): o mesmo quadro.
    ImageExportSettings s;
    s.format = ImageExportFormat::Png;
    const std::string png = temp_file("aurea_teste_terreno_export.png");
    AUREA_CHECK(e.start_image_export(s, png.c_str()).ok());
    AUREA_CHECK(terrain_wait_export(e));
    AUREA_CHECK(e.export_progress().result == Errc::Ok);
    test::Image8 exported;
    {
        Image decoded;
        AUREA_CHECK(load_shape3d_image(png, 4096, decoded));
        exported.width = decoded.width;
        exported.height = decoded.height;
        exported.rgba = decoded.pixels();
    }
    if (exported.width == shot.width && exported.height == shot.height) {
        u64 sum = 0;
        for (usize i = 0; i < shot.rgba.size(); ++i) sum += static_cast<u64>(std::abs(int(shot.rgba[i]) - int(exported.rgba[i])));
        const f64 mean = static_cast<f64>(sum) / static_cast<f64>(shot.rgba.size());
        std::printf("\n    export x prévia: diferença média %.2f", mean);
        AUREA_CHECK(mean < 6.0);
    } else {
        std::printf("\n    export %ux%u, prévia %ux%u", exported.width, exported.height, shot.width, shot.height);
        AUREA_CHECK(exported.width > 0 && exported.height > 0);
    }
    e.shutdown();
}
// 1.2.0 (F5): as ondas da água andam com o tempo (o clipe "Ondas") e o export
// do quadro sai igual à prévia do mesmo quadro.
AUREA_TEST(Gpu, TerrainWaterWavesMoveAndExportMatchesPreview) {
    Engine e;
    EngineConfig ec;
    ec.backend = new vk::Backend();
    ec.backendConfig.enableValidation = false;
    ec.disableAutosave = true;
    ec.workerCount = 2;
    if (!e.initialize(ec).ok()) { std::printf("(sem GPU Vulkan: pulado) "); return; }
    AUREA_CHECK(e.new_project(320, 180, 30.0, nullptr).ok());
    const Result<u64> id = e.add_terrain(static_cast<u32>(TerrainPreset::Islands), "Terreno");
    AUREA_CHECK(id.ok());
    if (!id.ok()) { e.shutdown(); return; }
    TerrainSpec spec;
    AUREA_CHECK(e.query_terrain(*id, spec));
    spec.resolution = 128; spec.textureSize = 512;
    spec.waterType = TerrainWaterType::Ocean; spec.waterColor = terrain_water_type_color(spec.waterType);
    spec.waveHeight = 2.0f; spec.windStrength = 1.0f;
    AUREA_CHECK(e.set_terrain(*id, spec).ok());
    auto seek = [&](i64 frame) {
        Command c;
        c.type = CommandType::PlaybackSeek;
        c.seek.time = tick_at(FrameIndex{frame}, 30.0);
        AUREA_CHECK(e.apply_command(c).ok());
    };
    seek(0);
    test::Image8 a;
    AUREA_CHECK(e.capture_frame_rgba(320, a.rgba, a.width, a.height).ok());
    seek(20);
    test::Image8 b;
    AUREA_CHECK(e.capture_frame_rgba(320, b.rgba, b.width, b.height).ok());
    (void)test::write_png(temp_file("aurea_teste_agua_q0.png"), a);
    (void)test::write_png(temp_file("aurea_teste_agua_q20.png"), b);
    u32 moved = 0;
    for (usize k = 0; k + 2 < a.rgba.size() && k + 2 < b.rgba.size(); k += 4)
        if (std::abs(int(a.rgba[k]) - int(b.rgba[k])) + std::abs(int(a.rgba[k + 1]) - int(b.rgba[k + 1])) + std::abs(int(a.rgba[k + 2]) - int(b.rgba[k + 2])) > 12) ++moved;
    std::printf("\n    ondas: %u px mudam entre o quadro 0 e o 20", moved);
    AUREA_CHECK(moved > 300);
    ImageExportSettings s;
    s.format = ImageExportFormat::Png;
    const std::string png = temp_file("aurea_teste_agua_export.png");
    AUREA_CHECK(e.start_image_export(s, png.c_str()).ok());
    AUREA_CHECK(terrain_wait_export(e));
    AUREA_CHECK(e.export_progress().result == Errc::Ok);
    Image decoded;
    AUREA_CHECK(load_shape3d_image(png, 4096, decoded));
    if (decoded.width == b.width && decoded.height == b.height) {
        const f64 mean = mean_diff(decoded.pixels(), b.rgba);
        std::printf("\n    export x prévia (quadro 20): diferença média %.2f", mean);
        AUREA_CHECK(mean < 6.0);
    } else {
        AUREA_CHECK(decoded.width > 0 && decoded.height > 0);
    }
    e.shutdown();
}
#endif
