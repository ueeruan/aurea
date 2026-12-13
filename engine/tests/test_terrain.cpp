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
#endif
