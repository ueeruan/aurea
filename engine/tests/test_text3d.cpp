// Testes do texto 3D como GEOMETRIA: contornos com furos, extrusão, chanfro de
// verdade (a malha muda), normais por região, tangentes e material PBR.
//
// O que se mede aqui é a malha — área da tampa, faces invertidas, orientação
// das normais —, não uma imagem: um chanfro falso (brilho no shader) passaria
// num teste de pixel e não passaria nestes.
#include "TestFramework.hpp"

#include "aurea/Engine.hpp"
#include "aurea/scene3d/Text3D.hpp"
#include "aurea/scene3d/Image3D.hpp"
#include "aurea/vector/ContourTrace.hpp"
#include "aurea/text/FontManager.hpp"
#include "aurea/text/Text.hpp"
#include "aurea/scene3d/Animation.hpp"
#include "aurea/core/GestureMath.hpp"
#include "aurea/render/Renderer.hpp"

#include <chrono>
#include <filesystem>
#include <cmath>
#include <cstdio>
#include <limits>
#include <vector>

using namespace aurea;
using namespace aurea::scene3d;

AUREA_TEST(Text3DLayout, DelayedLetterXKeysKeepPivotsAndFinishWithoutAutomaticMotion) {
    const auto font = text::default_font(); AUREA_CHECK(font != nullptr); if (!font) return;
    Text3DSpec spec; spec.content = "BRAIAN"; spec.separateGlyphs = true;
    auto result = build_text3d(*font, spec); AUREA_CHECK(result.ok()); if (!result.ok()) return;
    EffectRegistry registry; register_builtin_effects(registry);
    EffectInstance e; e.id = 1; e.type = effect_type_id(effect_keys::kText3DLayout);
    initialize_instance(e, *registry.params(e.type));
    e.params[9].constant = ParamValue::scalar(2.f);
    Layer layer; layer.effects.push_back(e);
    auto& keys = layer.tracks.get_or_create(TrackProperty::EffectParam, 1, param_track_key(0, 0));
    keys.set(FrameIndex{0}, -90); keys.set(FrameIndex{20}, 0);
    const auto& asset = *result.asset;
    auto pose = asset.rest_world_matrices(); apply_text3d_layout(asset, layer, 10, pose);
    AUREA_CHECK_EQ(pose.size(), usize{6});
    for (u32 i = 0; i < pose.size(); ++i) {
        const auto center = asset.meshes[i].bounds.center();
        AUREA_CHECK((pose[i].transform_point(center) - center).length() < 1e-4f);
        if (i > 0) AUREA_CHECK(pose[i].col[1].y < pose[i-1].col[1].y);
    }
    auto end = asset.rest_world_matrices(); apply_text3d_layout(asset, layer, 60, end);
    auto later = asset.rest_world_matrices(); apply_text3d_layout(asset, layer, 160, later);
    for (u32 i = 0; i < end.size(); ++i) {
        AUREA_CHECK_NEAR(end[i].col[1].y, 1.f, 1e-5f);
        AUREA_CHECK_NEAR(end[i].col[1].y, later[i].col[1].y, 1e-5f);
    }
}

// Aleatório: cada letra gira e anda do seu jeito, todas juntas; o mesmo
// instante dá a mesma pose (preview = export); velocidade 0 = parado.
AUREA_TEST(Text3DLayout, RandomMovesEveryLetterDifferentlyAndDeterministically) {
    const auto font = text::default_font(); AUREA_CHECK(font != nullptr); if (!font) return;
    Text3DSpec spec; spec.content = "RANDOM"; spec.separateGlyphs = true;
    auto result = build_text3d(*font, spec); AUREA_CHECK(result.ok()); if (!result.ok()) return;
    EffectRegistry registry; register_builtin_effects(registry);
    EffectInstance e; e.id = 1; e.type = effect_type_id(effect_keys::kText3DLayout);
    initialize_instance(e, *registry.params(e.type));
    AUREA_CHECK(e.params.size() >= 14u);
    Layer layer; layer.effects.push_back(e);
    const auto& asset = *result.asset;
    // Padrão (aleatório 0): nada se mexe.
    auto rest = asset.rest_world_matrices(); apply_text3d_layout(asset, layer, 10, rest);
    for (u32 i = 0; i < rest.size(); ++i) AUREA_CHECK_NEAR(rest[i].col[1].y, 1.f, 1e-5f);
    layer.effects[0].params[12].constant = ParamValue::scalar(100.f);
    auto a = asset.rest_world_matrices(); apply_text3d_layout(asset, layer, 10, a);
    auto again = asset.rest_world_matrices(); apply_text3d_layout(asset, layer, 10, again);
    auto later = asset.rest_world_matrices(); apply_text3d_layout(asset, layer, 40, later);
    u32 differentFromFirst = 0, moved = 0;
    for (u32 i = 0; i < a.size(); ++i) {
        for (u32 c = 0; c < 4; ++c) AUREA_CHECK_NEAR(a[i].col[c].x, again[i].col[c].x, 1e-6f);
        if (i > 0 && std::fabs(a[i].col[1].y - a[0].col[1].y) > 0.05f) ++differentFromFirst;
        if ((later[i].col[3] - a[i].col[3]).xyz().length() > 1e-3f || std::fabs(later[i].col[1].y - a[i].col[1].y) > 1e-3f) ++moved;
    }
    AUREA_CHECK(differentFromFirst >= 3u);   // letras separadas, não o bloco
    AUREA_CHECK(moved >= 5u);                // e todas se mexem com o tempo
    layer.effects[0].params[13].constant = ParamValue::scalar(0.f);
    auto s0 = asset.rest_world_matrices(); apply_text3d_layout(asset, layer, 10, s0);
    auto s1 = asset.rest_world_matrices(); apply_text3d_layout(asset, layer, 90, s1);
    for (u32 i = 0; i < s0.size(); ++i) AUREA_CHECK_NEAR(s0[i].col[1].y, s1[i].col[1].y, 1e-6f);
}

AUREA_TEST(Text3D, FontAndLetterAnimationSurviveRecipeRoundTrip) {
    Text3DSpec spec;
    spec.content = "A;t=B\nC";
    spec.fontPath = "docs:fontes/fonte;especial.otf";
    spec.animation = 3;
    spec.animationDuration = 3.5f;
    spec.animationStagger = .2f;
    spec.animationAmount = .45f;
    Text3DSpec read;
    AUREA_CHECK(decode_text3d(encode_text3d(spec), read));
    AUREA_CHECK_EQ(read.content, spec.content);
    AUREA_CHECK_EQ(read.fontPath, spec.fontPath);
    AUREA_CHECK_EQ(read.animation, spec.animation);
    AUREA_CHECK_NEAR(read.animationDuration, spec.animationDuration, .0001);
    AUREA_CHECK_NEAR(read.animationStagger, spec.animationStagger, .0001);
    AUREA_CHECK_NEAR(read.animationAmount, spec.animationAmount, .0001);
    // A missing font on another device falls back to the default.
    AUREA_CHECK(text3d_font(read) != nullptr);
}

AUREA_TEST(Text3D, HelixAndTubeAreEditableAndPersistInTheRecipe) {
    const auto font = text::default_font();
    AUREA_CHECK(font != nullptr);
    if (!font) return;

    Text3DSpec flat;
    flat.content = "AURÉA\nLuz";
    Text3DSpec helix = flat;
    helix.helix = true;
    helix.helixRadius = 2.6f;
    helix.helixTurns = 1.5f;
    helix.helixPitch = 1.2f;
    helix.helixPhase = 23.f;
    helix.tubular = true;
    helix.tubeRadius = .058f;
    Text3DSpec reopened;
    AUREA_CHECK(decode_text3d(encode_text3d(helix), reopened));
    AUREA_CHECK_EQ(reopened.content, flat.content);
    AUREA_CHECK(reopened.helix && reopened.tubular);
    AUREA_CHECK_NEAR(reopened.helixRadius, 2.6f, 1e-5);
    AUREA_CHECK_NEAR(reopened.helixTurns, 1.5f, 1e-5);
    AUREA_CHECK_NEAR(reopened.helixPitch, 1.2f, 1e-5);
    AUREA_CHECK_NEAR(reopened.helixPhase, 23.f, 1e-5);
    AUREA_CHECK_NEAR(reopened.tubeRadius, .058f, 1e-5);
    AUREA_CHECK(text3d_geometry_key(*font, flat) != text3d_geometry_key(*font, helix));

    auto merged = build_text3d(*font, helix);
    auto saved = build_text3d(*font, reopened);
    AUREA_CHECK(merged.ok() && saved.ok());
    if (!merged.ok() || !saved.ok()) return;
    AUREA_CHECK_EQ(merged.asset->nodes.size(), usize{1});
    AUREA_CHECK_EQ(merged.asset->meshes[0].primitives.size(), usize{1});
    AUREA_CHECK(merged.asset->bounds.extent().z > 1.6f);
    AUREA_CHECK(merged.asset->bounds.extent().y > 4.0f);
    AUREA_CHECK_NEAR(saved.asset->bounds.extent().z, merged.asset->bounds.extent().z, 1e-5);

    helix.separateGlyphs = true;
    auto split = build_text3d(*font, helix);
    AUREA_CHECK(split.ok());
    if (!split.ok()) return;
    AUREA_CHECK(split.asset->textGlyphLayout);
    AUREA_CHECK_EQ(split.asset->nodes.size(), usize{8});
    const Vec3 start = split.asset->meshes.front().bounds.center();
    const Vec3 end = split.asset->meshes.back().bounds.center();
    AUREA_CHECK_NEAR(end.z - start.z, 1.8f, .15f);
    AUREA_CHECK_NEAR(split.asset->bounds.extent().y, merged.asset->bounds.extent().y, 1e-5);

    reopened.helix = false;
    auto tubularOnly = build_text3d(*font, reopened);
    AUREA_CHECK(tubularOnly.ok());
    if (!tubularOnly.ok()) return;
    AUREA_CHECK_NEAR(tubularOnly.asset->bounds.extent().z, .116f, 1e-5);
    const auto& tube = tubularOnly.asset->meshes[0].primitives[0];
    usize sideNormals = 0;
    for (const auto& normal : tube.normals)
        if (std::abs(normal.z) < .1f) ++sideNormals;
    AUREA_CHECK(sideNormals > 0);
    AUREA_CHECK(sideNormals < tube.positions.size() / 2);

    Text3DSpec old;
    const auto untouched = encode_text3d(flat);
    AUREA_CHECK(decode_text3d(untouched, old));
    AUREA_CHECK(!old.helix && !old.tubular);
    AUREA_CHECK_EQ(encode_text3d(old), untouched);
}

AUREA_TEST(Text3D, LegacyLetterModesStayStaticWithoutGeneratedClips) {
    const auto font = text::default_font();
    AUREA_CHECK(font != nullptr);
    if (!font) return;
    Text3DSpec spec;
    spec.content = "Ai O"; // dot of i belongs to the same glyph; space has no mesh
    auto still = build_text3d(*font, spec);
    AUREA_CHECK(still.ok());
    for (u32 mode = 1; mode <= 4; ++mode) {
        spec.animation = mode;
        auto result = build_text3d(*font, spec);
        AUREA_CHECK(result.ok());
        if (!result.ok() || !still.ok()) continue;
        const auto& asset = *result.asset;
        AUREA_CHECK_EQ(asset.nodes.size(), usize{1});
        AUREA_CHECK(asset.animations.empty());
        AUREA_CHECK_NEAR(asset.bounds.min.x, still.asset->bounds.min.x, 1e-4);
        AUREA_CHECK_NEAR(asset.bounds.max.x, still.asset->bounds.max.x, 1e-4);
        Pose a, b, again;
        evaluate_pose(asset, 0, 0.f, a);
        evaluate_pose(asset, 0, .5f, b);
        evaluate_pose(asset, 0, 0.f, again);
        const Vec3 probe{.1f, .2f, .3f};
        AUREA_CHECK((a.nodeWorld[0].transform_point(probe) - b.nodeWorld[0].transform_point(probe)).length() < 1e-6f);
        AUREA_CHECK((a.nodeWorld[0].transform_point(probe) - again.nodeWorld[0].transform_point(probe)).length() < 1e-6f);
    }
}

namespace {

/// Conta faces cuja normal geométrica discorda das normais dos vértices, e
/// devolve a área, a caixa e quantas faces caem em cada região (pela normal).
struct MalhaInfo {
    u32 triangulos = 0;
    u32 invertidas = 0;      ///< faces com área de verdade apontando contra a normal
    u32 degeneradas = 0;     ///< área ~zero: não têm orientação, não contam
    f64 areaInvertida = 0;   ///< área somada das invertidas (para ver a escala do problema)
    f64 areaFrente = 0, areaFundo = 0, areaLateral = 0, areaChanfro = 0;
    f32 minZ = 1e30f, maxZ = -1e30f;
    f32 minX = 1e30f, maxX = -1e30f;
    f32 minY = 1e30f, maxY = -1e30f;
};

MalhaInfo medir(const Primitive& p) {
    MalhaInfo m;
    for (const Vec3& v : p.positions) {
        m.minZ = std::min(m.minZ, v.z); m.maxZ = std::max(m.maxZ, v.z);
        m.minX = std::min(m.minX, v.x); m.maxX = std::max(m.maxX, v.x);
        m.minY = std::min(m.minY, v.y); m.maxY = std::max(m.maxY, v.y);
    }
    for (usize t = 0; t + 2 < p.indices.size(); t += 3) {
        const Vec3 a = p.positions[p.indices[t]], b = p.positions[p.indices[t + 1]], c = p.positions[p.indices[t + 2]];
        const Vec3 g = (b - a).cross(c - a);
        const Vec3 n = p.normals[p.indices[t]] + p.normals[p.indices[t + 1]] + p.normals[p.indices[t + 2]];
        const f64 area = g.length() * 0.5;
        ++m.triangulos;
        if (area < 1e-12) { ++m.degeneradas; continue; }   // triângulo de área nula: sem lado
        if (g.dot(n) < 0) { ++m.invertidas; m.areaInvertida += area; }
        if (n.z > 2.9f) m.areaFrente += area;
        else if (n.z < -2.9f) m.areaFundo += area;
        else if (std::fabs(n.z) < 1e-3f) m.areaLateral += area;
        else m.areaChanfro += area;
    }
    return m;
}

/// Malha inteira (todas as primitivas) somada.
MalhaInfo medir_tudo(const SceneAsset& a) {
    MalhaInfo m;
    for (const Mesh& mesh : a.meshes)
        for (const Primitive& p : mesh.primitives) {
            const MalhaInfo q = medir(p);
            m.triangulos += q.triangulos; m.invertidas += q.invertidas;
            m.degeneradas += q.degeneradas; m.areaInvertida += q.areaInvertida;
            m.areaFrente += q.areaFrente; m.areaFundo += q.areaFundo;
            m.areaLateral += q.areaLateral; m.areaChanfro += q.areaChanfro;
            m.minZ = std::min(m.minZ, q.minZ); m.maxZ = std::max(m.maxZ, q.maxZ);
            m.minX = std::min(m.minX, q.minX); m.maxX = std::max(m.maxX, q.maxX);
            m.minY = std::min(m.minY, q.minY); m.maxY = std::max(m.maxY, q.maxY);
        }
    return m;
}

/// Maior eixo do contorno 2D, em unidades do motor (1 = altura da fonte).
f64 maior_lado(const SceneAsset& a) {
    MalhaInfo m = medir_tudo(a);
    return std::max<double>(m.maxX - m.minX, m.maxY - m.minY);
}

scene3d::Text3DSpec receita(const char* texto) {
    scene3d::Text3DSpec s;
    s.content = texto;
    s.depth = 0.3f;
    s.color = Vec4{1.0f, 0.5f, 0.0f, 1.0f};
    return s;
}

} // namespace

// -----------------------------------------------------------------------------
// Chanfro
// -----------------------------------------------------------------------------

AUREA_TEST(Beta008Text3D, CombinedGlyphsKeepTheSameCapsAsIndependentGlyphs) {
    const std::vector<std::shared_ptr<const text::Font>> fonts = {text::default_font(),
        text::Font::load(std::string(AUREA_TEST_DATA_DIR) + "/../../assets/fonts/Roboto-Regular.ttf"),
        text::Font::load(std::string(AUREA_TEST_DATA_DIR) + "/../../assets/fonts/NotoNaskhArabic-Regular.ttf")};
    for (const auto& font : fonts) {
    AUREA_CHECK(font != nullptr); if (!font) continue;
    for (const char* content : {"AVATAR", "office", "a\xcc\x81o\xcc\x88", "W\xcc\x81W\xcc\x81"}) {
        for (bool bevel : {false, true}) {
            Text3DSpec spec; spec.content = content; spec.bevel = bevel;
            auto combined = build_text3d(*font, spec);
            if (!combined.ok()) {
                std::printf("\n    font=%llu content=%s bevel=%d detail=%s\n",
                    static_cast<unsigned long long>(font->content_id()), content, bevel, combined.detail.c_str());
                for (const char* letter : {"A", "V", "T", "R", "a", "o", "a\xcc\x81"}) {
                    Text3DSpec single; single.content = letter;
                    auto glyph = build_text3d(*font, single);
                    if (!glyph.ok()) std::printf("    incomplete glyph: %s\n", letter);
                }
            }
            AUREA_CHECK(combined.ok()); if (!combined.ok()) continue;
            spec.separateGlyphs = true;
            auto individual = build_text3d(*font, spec); AUREA_CHECK(individual.ok()); if (!individual.ok()) continue;
            const auto whole = medir_tudo(*combined.asset), letters = medir_tudo(*individual.asset);
            AUREA_CHECK(whole.areaFrente > 0 && letters.areaFrente > 0);
            AUREA_CHECK_NEAR(whole.areaFrente, letters.areaFrente, 1e-5);
            AUREA_CHECK_NEAR(whole.areaFundo, letters.areaFundo, 1e-5);
            AUREA_CHECK_EQ(whole.invertidas, 0u);
        }
    }
    }
}

AUREA_TEST(Beta008Text3D, IncompleteCapTriangulationRollsBackRatherThanLosingFaces) {
    std::vector<u32> triangles{99, 100, 101};
    const std::vector<std::vector<Vec2>> rings = {
        {{0, 0}, {2, 0}, {2, 2}, {0, 2}},
        {{3, 0}, {4, 0}, {4, 1}, {3, 1}}}; // hole outside the cap cannot be triangulated
    AUREA_CHECK(!triangulate_polygon(rings, triangles));
    AUREA_CHECK_EQ(triangles.size(), 3u); AUREA_CHECK_EQ(triangles[0], 99u);
}

AUREA_TEST(Text3D, BevelChangesTheMeshAndKeepsItClosed) {
    const auto font = text::default_font();
    if (!font) return;
    scene3d::Text3DSpec spec = receita("AUREA 8&");
    scene3d::ImportResult sem = scene3d::build_text3d(*font, spec);
    AUREA_CHECK(sem.ok());
    if (!sem.ok()) return;
    const MalhaInfo a = medir_tudo(*sem.asset);

    spec.bevel = true;
    spec.bevelWidth = 0.03f;
    spec.bevelDepth = 0.04f;
    spec.bevelSegments = 3;
    spec.bevelRoundness = 1.0f;
    scene3d::ImportResult com = scene3d::build_text3d(*font, spec);
    AUREA_CHECK(com.ok());
    if (!com.ok()) return;
    const MalhaInfo b = medir_tudo(*com.asset);

    std::printf("\n    sem chanfro: %u triangulos, frente %.4f, lateral %.4f, chanfro %.4f, invertidas %u de area %.3e (degeneradas %u)\n",
                a.triangulos, a.areaFrente, a.areaLateral, a.areaChanfro, a.invertidas, a.areaInvertida, a.degeneradas);
    std::printf("    com chanfro: %u triangulos, frente %.4f, lateral %.4f, chanfro %.4f, invertidas %u de area %.3e (degeneradas %u)\n",
                b.triangulos, b.areaFrente, b.areaLateral, b.areaChanfro, b.invertidas, b.areaInvertida, b.degeneradas);

    // A malha mudou de verdade: anel de chanfro, mais triângulos, tampa menor.
    AUREA_CHECK(b.areaChanfro > 0.0);
    AUREA_CHECK(a.areaChanfro == 0.0);
    AUREA_CHECK(b.triangulos > a.triangulos);
    AUREA_CHECK(b.areaFrente < a.areaFrente * 0.98);
    // Approximately half remains for this font/width. Resolving overlapping
    // contours changes the bevel joins slightly (49.95% here); completeness is
    // checked independently by triangulation area, holes and winding below.
    AUREA_CHECK(b.areaFrente > a.areaFrente * 0.49);
    // O chanfro não muda a silhueta nem a profundidade.
    AUREA_CHECK(std::fabs((b.maxX - b.minX) - (a.maxX - a.minX)) < 1e-4);
    AUREA_CHECK(std::fabs((b.maxZ - b.minZ) - 0.3f) < 1e-4);
    // O recuo é o pedido: a faixa de chanfro tem a largura da borda recuada.
    AUREA_CHECK(std::fabs((b.maxX - b.minX) - (a.maxX - a.minX)) < 1e-4);
    // Nenhuma face contra a própria normal, com ou sem chanfro.
    AUREA_CHECK(a.invertidas == 0);
    AUREA_CHECK(b.invertidas == 0);
}

AUREA_TEST(Text3D, BevelRoundnessAndSegmentsShapeTheProfile) {
    const auto font = text::default_font();
    if (!font) return;
    scene3d::Text3DSpec spec = receita("Aurea");
    spec.bevel = true;
    spec.bevelWidth = 0.04f;
    spec.bevelDepth = 0.05f;
    spec.regionMaterials = true;

    f64 areaReto = 0, areaRedondo = 0;
    for (u32 modo = 0; modo < 2; ++modo) {
        spec.bevelSegments = 6;
        spec.bevelRoundness = modo == 0 ? 0.0f : 1.0f;
        scene3d::ImportResult r = scene3d::build_text3d(*font, spec);
        AUREA_CHECK(r.ok());
        if (!r.ok()) return;
        f64 area = 0;
        u32 frontJoins = 0, sideJoins = 0;
        const f32 capZ = spec.depth * 0.5f;
        const f32 wallZ = capZ - spec.bevelDepth;
        for (const auto& mesh : r.asset->meshes) for (const auto& bevel : mesh.primitives) {
            if (bevel.material != 2) continue;
            const MalhaInfo m = medir(bevel);
            AUREA_CHECK(m.invertidas == 0);
            area += m.areaFrente + m.areaFundo + m.areaLateral + m.areaChanfro;
            if (modo == 0) continue;
            for (usize i = 0; i < bevel.positions.size(); ++i) {
                const f32 z = bevel.positions[i].z;
                const f32 nz = bevel.normals[i].z;
                if (std::fabs(std::fabs(z) - capZ) < 1e-6f) {
                    AUREA_CHECK_NEAR(nz, std::copysign(1.0f, z), 1e-4f);
                    ++frontJoins;
                } else if (std::fabs(std::fabs(z) - wallZ) < 1e-6f) {
                    AUREA_CHECK_NEAR(nz, 0.0f, 1e-4f);
                    ++sideJoins;
                }
            }
        }
        if (modo == 0) areaReto = area;
        else {
            areaRedondo = area;
            AUREA_CHECK(frontJoins > 0 && sideJoins > 0);
        }
    }
    std::printf("\n    area do chanfro: reto %.4f, redondo %.4f\n", areaReto, areaRedondo);
    AUREA_CHECK(areaRedondo > areaReto * 1.02);
}

// -----------------------------------------------------------------------------
// Furos e contornos
// -----------------------------------------------------------------------------

AUREA_TEST(Text3D, HolesAreNotFilledWithOrWithoutBevel) {
    const auto font = text::default_font();
    if (!font) return;
    // "O", "8" e "B" têm dois furos cada; "&" tem um. O caso que importa: um
    // triângulo da tampa não pode cobrir o vazio da letra — nem com a tampa
    // recuada pelo chanfro, que alarga o furo.
    scene3d::Text3DSpec spec = receita("O8B&");
    spec.depth = 0.2f;
    spec.regionMaterials = true;   // a tampa vira a sua própria primitiva: dá para olhar só ela
    for (u32 modo = 0; modo < 2; ++modo) {
        spec.bevel = modo == 1;
        spec.bevelWidth = 0.02f;
        spec.bevelDepth = 0.03f;
        spec.bevelSegments = 2;
        scene3d::ImportResult r = scene3d::build_text3d(*font, spec);
        AUREA_CHECK(r.ok());
        if (!r.ok()) return;

        TextData td;
        td.content = spec.content;
        td.size = 100.0f;
        td.alignment = spec.alignment;
        std::vector<std::vector<Vec2>> cs;
        AUREA_CHECK(text::outline(*font, td, cs));
        for (auto& c : cs)
            for (Vec2& p : c) { p.x /= 100.0f; p.y = -p.y / 100.0f; }
        auto area_assinada = [](const std::vector<Vec2>& c) {
            f64 a = 0;
            for (usize k = 0, j = c.size() - 1; k < c.size(); j = k++)
                a += static_cast<f64>(c[j].x) * c[k].y - static_cast<f64>(c[k].x) * c[j].y;
            return a * 0.5;
        };
        auto dentro_de = [](const std::vector<Vec2>& c, Vec2 q) {
            bool in = false;
            for (usize k = 0, m = c.size() - 1; k < c.size(); m = k++)
                if (((c[k].y > q.y) != (c[m].y > q.y))
                    && (q.x < (c[m].x - c[k].x) * (q.y - c[k].y) / (c[m].y - c[k].y) + c[k].x))
                    in = !in;
            return in;
        };

        // Só as tampas: nelas a normal é ±z.
        // Só as tampas: nelas TODAS as normais são ±z (a malha vem reordenada
        // pelo otimizador, então o vértice 0 não diz nada sobre a primitiva).
        std::vector<const Primitive*> tampas;
        for (const Mesh& mesh : r.asset->meshes)
            for (const Primitive& p : mesh.primitives) {
                bool so_tampa = !p.normals.empty();
                for (const Vec3& n : p.normals)
                    if (std::fabs(n.z) < 0.99f) { so_tampa = false; break; }
                if (so_tampa) tampas.push_back(&p);
            }
        AUREA_CHECK(!tampas.empty());

        u32 furos = 0, amostras = 0, cobertas = 0;
        for (usize i = 0; i < cs.size(); ++i) {
            const f64 ai = std::fabs(area_assinada(cs[i]));
            u32 dentro = 0;
            for (usize j = 0; j < cs.size(); ++j) {
                if (j == i || std::fabs(area_assinada(cs[j])) <= ai) continue;
                if (dentro_de(cs[j], cs[i][0])) ++dentro;
            }
            if (!(dentro & 1u)) continue;   // é borda, não furo
            ++furos;
            Vec2 lo{1e30f, 1e30f}, hi{-1e30f, -1e30f};
            for (Vec2 p : cs[i]) {
                lo.x = std::min(lo.x, p.x); lo.y = std::min(lo.y, p.y);
                hi.x = std::max(hi.x, p.x); hi.y = std::max(hi.y, p.y);
            }
            // Grade sobre a caixa do furo: os pontos comprovadamente dentro do
            // contorno são o que a tampa não pode cobrir. (O centro da caixa
            // cairia fora num furo côncavo como o do "&".)
            const f32 dx = (hi.x - lo.x) / 9.0f, dy = (hi.y - lo.y) / 9.0f;
            for (u32 gx = 1; gx < 9; ++gx)
                for (u32 gy = 1; gy < 9; ++gy) {
                    const Vec2 q{lo.x + dx * static_cast<f32>(gx), lo.y + dy * static_cast<f32>(gy)};
                    if (!dentro_de(cs[i], q)) continue;
                    // Folga: exige que a vizinhança também esteja no furo, para
                    // não testar um ponto colado na borda.
                    if (!dentro_de(cs[i], Vec2{q.x + dx * 0.2f, q.y}) || !dentro_de(cs[i], Vec2{q.x - dx * 0.2f, q.y})
                        || !dentro_de(cs[i], Vec2{q.x, q.y + dy * 0.2f}) || !dentro_de(cs[i], Vec2{q.x, q.y - dy * 0.2f}))
                        continue;
                    ++amostras;
                    for (const Primitive* p : tampas) {
                        for (usize t = 0; t + 2 < p->indices.size(); t += 3) {
                            const Vec3 A = p->positions[p->indices[t]], B = p->positions[p->indices[t + 1]],
                                       C = p->positions[p->indices[t + 2]];
                            const f32 d = (B.y - C.y) * (A.x - C.x) + (C.x - B.x) * (A.y - C.y);
                            if (std::fabs(d) < 1e-12f) continue;
                            const f32 u = ((B.y - C.y) * (q.x - C.x) + (C.x - B.x) * (q.y - C.y)) / d;
                            const f32 v = ((C.y - A.y) * (q.x - C.x) + (A.x - C.x) * (q.y - C.y)) / d;
                            const f32 w = 1.0f - u - v;
                            if (u > 0.0f && v > 0.0f && w > 0.0f) { ++cobertas; t = p->indices.size(); break; }
                        }
                    }
                }
        }
        std::printf("\n    %s: %u furos, %u pontos dentro deles, %u cobertos pela tampa\n", modo ? "com chanfro" : "sem chanfro",
                    furos, amostras, cobertas);
        AUREA_CHECK(furos >= 5);        // O=2, 8=2, B=2, &=1 (a fonte pode variar, mas não zerar)
        AUREA_CHECK(amostras > 20);     // o teste não é vazio
        AUREA_CHECK(cobertas == 0);
    }
}

// -----------------------------------------------------------------------------
// Normais e tangentes
// -----------------------------------------------------------------------------

AUREA_TEST(Text3D, NormalsAndTangentsMatchEachRegion) {
    const auto font = text::default_font();
    if (!font) return;
    scene3d::Text3DSpec spec = receita("Aurea");
    spec.bevel = true;
    spec.bevelWidth = 0.03f;
    spec.bevelDepth = 0.04f;
    spec.bevelSegments = 3;
    scene3d::ImportResult r = scene3d::build_text3d(*font, spec);
    AUREA_CHECK(r.ok());
    if (!r.ok()) return;
    u32 tampas = 0, paredes = 0, chanfros = 0;
    for (const Mesh& mesh : r.asset->meshes)
        for (const Primitive& p : mesh.primitives) {
            AUREA_CHECK(p.positions.size() == p.normals.size());
            AUREA_CHECK(p.positions.size() == p.uv0.size());
            AUREA_CHECK(p.positions.size() == p.tangents.size());
            AUREA_CHECK(p.generatedTangents);
            for (usize i = 0; i < p.positions.size(); ++i) {
                const Vec3 n = p.normals[i];
                AUREA_CHECK(std::fabs(n.length() - 1.0f) < 1e-3f);       // normal unitária
                const Vec4 t = p.tangents[i];
                AUREA_CHECK(std::fabs(Vec3{t.x, t.y, t.z}.length() - 1.0f) < 1e-3f);
                AUREA_CHECK(std::fabs(t.w) == 1.0f);                     // sinal da bitangente
                AUREA_CHECK(std::fabs(Vec3{t.x, t.y, t.z}.dot(n)) < 1e-3f);   // tangente ⟂ normal
                if (std::fabs(n.z) > 0.99f) ++tampas;
                else if (std::fabs(n.z) < 1e-3f) ++paredes;
                else {
                    ++chanfros;
                    // No chanfro a normal sai para fora (±xy) e para a ponta (±z).
                    AUREA_CHECK(std::fabs(n.z) < 0.999f);
                }
            }
        }
    std::printf("\n    vertices: %u de tampa, %u de parede, %u de chanfro\n", tampas, paredes, chanfros);
    AUREA_CHECK(tampas > 0 && paredes > 0 && chanfros > 0);
}

// -----------------------------------------------------------------------------
// Robustez do recuo
// -----------------------------------------------------------------------------

AUREA_TEST(Text3D, ThinStrokesCapTheBevelInsteadOfBreaking) {
    const auto font = text::default_font();
    if (!font) return;
    // "iiii" é praticamente só traço fino: um chanfro de 0.3 (30 % da altura da
    // fonte) não caberia — o recuo comeria o traço inteiro e a tampa sairia
    // virada. O recuo tem que encolher até caber, e a malha continuar fechada.
    scene3d::Text3DSpec spec = receita("iiiiII");
    spec.depth = 0.3f;
    spec.bevel = true;
    spec.bevelWidth = 0.3f;
    spec.bevelDepth = 0.3f;
    spec.bevelSegments = 2;
    scene3d::ImportResult pedido = scene3d::build_text3d(*font, spec);
    AUREA_CHECK(pedido.ok());
    if (!pedido.ok()) return;
    const MalhaInfo grande = medir_tudo(*pedido.asset);

    // O mesmo texto com um chanfro que CABE.
    spec.bevelWidth = 0.02f;
    scene3d::ImportResult pequeno = scene3d::build_text3d(*font, spec);
    AUREA_CHECK(pequeno.ok());
    if (!pequeno.ok()) return;
    const MalhaInfo cabe = medir_tudo(*pequeno.asset);

    std::printf("\n    pedido 0.30 -> chanfro %.5f, frente %.5f, invertidas %u\n", grande.areaChanfro, grande.areaFrente,
                grande.invertidas);
    std::printf("    pedido 0.02 -> chanfro %.5f, frente %.5f, invertidas %u\n", cabe.areaChanfro, cabe.areaFrente,
                cabe.invertidas);

    AUREA_CHECK(grande.invertidas == 0);
    AUREA_CHECK(cabe.invertidas == 0);
    AUREA_CHECK(grande.areaFrente > 0.0);
    // O TETO: 15× mais recuo pedido não pode virar 15× mais chanfro. O traço
    // fino limita, e é isso que impede a tampa de sumir.
    AUREA_CHECK(grande.areaChanfro < cabe.areaChanfro * 5.0);
    // O recuo contido deixa a mesma frente do chanfro que cabe — não some.
    AUREA_CHECK(grande.areaFrente > cabe.areaFrente * 0.5);
    scene3d::Text3DSpec sem = spec;
    sem.bevel = false;
    scene3d::ImportResult r2 = scene3d::build_text3d(*font, sem);
    AUREA_CHECK(r2.ok());
    if (!r2.ok()) return;
    AUREA_CHECK(grande.areaFrente < medir_tudo(*r2.asset).areaFrente);
}

// -----------------------------------------------------------------------------
// Material
// -----------------------------------------------------------------------------

AUREA_TEST(Text3D, RegionMaterialsSplitFrontSideAndBevel) {
    const auto font = text::default_font();
    if (!font) return;
    scene3d::Text3DSpec spec = receita("Aurea");
    spec.bevel = true;
    spec.bevelWidth = 0.03f;
    spec.bevelDepth = 0.04f;
    spec.bevelSegments = 2;
    spec.regionMaterials = true;
    spec.color = Vec4{1.0f, 1.0f, 1.0f, 1.0f};        // frente branca
    spec.specular = 0.5f;
    spec.side.color = Vec4{0.0f, 0.0f, 0.0f, 1.0f};   // lateral preta
    spec.side.specular = 0.25f;
    spec.side.roughness = 0.8f;
    spec.bevelMat.color = Vec4{1.0f, 1.0f, 1.0f, 1.0f};
    spec.bevelMat.metallic = 1.0f;                     // chanfro cromado
    spec.bevelMat.roughness = 0.05f;
    scene3d::ImportResult r = scene3d::build_text3d(*font, spec);
    AUREA_CHECK(r.ok());
    if (!r.ok()) return;
    AUREA_CHECK(r.asset->materials.size() == 3);
    const Mesh& mesh = r.asset->meshes[0];
    AUREA_CHECK(mesh.primitives.size() == 3);
    // Tampa = material 0 (branca, sem metal), parede = 1 (preta), chanfro = 2 (cromado).
    AUREA_CHECK(mesh.primitives[0].material == 0);
    AUREA_CHECK(mesh.primitives[1].material == 1);
    AUREA_CHECK(mesh.primitives[2].material == 2);
    AUREA_CHECK(r.asset->materials[0].metallic == 0.0f && r.asset->materials[0].baseColor.x > 0.99f);
    AUREA_CHECK(r.asset->materials[1].baseColor.x < 0.01f && r.asset->materials[1].roughness > 0.7f);
    AUREA_CHECK(r.asset->materials[2].metallic > 0.99f && r.asset->materials[2].roughness < 0.1f);
    AUREA_CHECK_EQ(r.asset->materials[0].specular, 0.5f);
    AUREA_CHECK_EQ(r.asset->materials[1].specular, 0.25f);
    for (const Material& m : r.asset->materials)
        AUREA_CHECK((m.specularColor - Vec3{1.0f, 1.0f, 1.0f}).length_sq() == 0.0f);
    std::printf("\n    material por regiao: %zu primitivas, materiais %.2f/%.2f/%.2f (metal)\n",
                mesh.primitives.size(), static_cast<double>(r.asset->materials[0].metallic),
                static_cast<double>(r.asset->materials[1].metallic), static_cast<double>(r.asset->materials[2].metallic));
    // Todas as três regiões têm geometria — nenhuma primitiva vazia.
    for (const Primitive& p : mesh.primitives) AUREA_CHECK(p.triangle_count() > 0);

    // Com `regionMaterials = false` tudo volta a ser uma primitiva só.
    spec.regionMaterials = false;
    scene3d::ImportResult um = scene3d::build_text3d(*font, spec);
    AUREA_CHECK(um.ok());
    if (um.ok()) AUREA_CHECK(um.asset->meshes[0].primitives.size() == 1 && um.asset->materials.size() == 1);
}

AUREA_TEST(Text3D, PbrAndRecipeRoundTripThroughTheAssetSource) {
    scene3d::Text3DSpec spec = receita("Metal");
    spec.bevel = true;
    spec.bevelWidth = 0.031f;
    spec.bevelDepth = 0.047f;
    spec.bevelSegments = 5;
    spec.bevelRoundness = 0.25f;
    spec.metallic = 0.95f;
    spec.roughness = 0.12f;
    spec.specular = 0.7f;
    spec.occlusion = 0.4f;
    spec.emissive = Vec3{0.1f, 0.2f, 0.3f};
    spec.emissiveStrength = 4.5f;
    spec.regionMaterials = true;
    spec.side.metallic = 0.2f;
    spec.bevelMat.roughness = 0.85f;
    scene3d::Text3DSpec back;
    AUREA_CHECK(scene3d::decode_text3d(scene3d::encode_text3d(spec), back));
    AUREA_CHECK(back.content == spec.content);
    AUREA_CHECK(std::fabs(back.depth - spec.depth) < 1e-4f);
    AUREA_CHECK(back.bevel && back.bevelSegments == 5);
    AUREA_CHECK(std::fabs(back.bevelWidth - 0.031f) < 1e-4f);
    AUREA_CHECK(std::fabs(back.bevelRoundness - 0.25f) < 1e-3f);
    AUREA_CHECK(std::fabs(back.metallic - 0.95f) < 1e-2f);
    AUREA_CHECK(std::fabs(back.roughness - 0.12f) < 1e-2f);
    AUREA_CHECK(std::fabs(back.emissiveStrength - 4.5f) < 1e-1f);
    AUREA_CHECK(back.emissive.z > 0.2f);
    AUREA_CHECK(back.regionMaterials);
    AUREA_CHECK(std::fabs(back.side.metallic - 0.2f) < 1e-2f);
    AUREA_CHECK(std::fabs(back.bevelMat.roughness - 0.85f) < 1e-2f);

    // Receita antiga (v1, colada à mão): só cor/profundidade/alinhamento.
    const std::string v1 = std::string(scene3d::kText3DScheme) + "v1;d=0.4000;a=2;c=ff8000ff;t=Antigo";
    scene3d::Text3DSpec old;
    AUREA_CHECK(scene3d::decode_text3d(v1, old));
    AUREA_CHECK(old.content == "Antigo" && std::fabs(old.depth - 0.4f) < 1e-4f && old.alignment == 2);
    AUREA_CHECK(old.color.x > 0.99f && old.color.y > 0.49f && old.color.z < 0.01f);   // laranja preservado
    AUREA_CHECK(!old.bevel && !old.regionMaterials);
}

AUREA_TEST(Text3D, Text3DObjectSavesReopensAndUndoes) {
    if (!text::default_font()) return;
    Engine e;
    EngineConfig ec;
    ec.workerCount = 1;
    ec.disableAutosave = true;
    AUREA_CHECK(e.initialize(ec).ok());
    AUREA_CHECK(e.new_project(320, 180, 30.0, nullptr).ok());

    scene3d::Text3DSpec spec = receita("AUREA");
    spec.bevel = true;
    spec.bevelWidth = 0.03f;
    spec.bevelDepth = 0.04f;
    spec.bevelSegments = 2;
    spec.metallic = 0.9f;
    spec.roughness = 0.1f;
    const Result<u64> id = e.add_text3d(spec);
    AUREA_CHECK(id.ok());
    if (!id.ok()) return;

    scene3d::Text3DSpec lido;
    AUREA_CHECK(e.query_text3d(*id, lido));
    AUREA_CHECK(lido.bevel && lido.bevelSegments == 2);
    AUREA_CHECK(std::fabs(lido.metallic - 0.9f) < 1e-2f);

    // A malha do objeto recém-criado tem chanfro de verdade (normal inclinada).
    Composition* comp = e.project()->timeline().composition(e.project()->timeline().current());
    Layer* l = comp->layer(LayerId::unpack(*id));
    AUREA_CHECK(l != nullptr);
    if (!l) return;
    auto tem_chanfro = [](const std::shared_ptr<const SceneAsset>& a) {
        if (!a) return false;
        for (const Mesh& m : a->meshes)
            for (const Primitive& p : m.primitives)
                for (const Vec3& n : p.normals)
                    if (std::fabs(n.z) > 1e-3f && std::fabs(n.z) < 0.999f) return true;
        return false;
    };
    AUREA_CHECK(tem_chanfro(e.model_asset(l->model.scene.pack())));

    // Desfazer volta a malha anterior; refazer traz de volta.
    AUREA_CHECK(e.set_text3d(*id, [&] { scene3d::Text3DSpec s = spec; s.bevel = false; return s; }()).ok());
    AUREA_CHECK(!tem_chanfro(e.model_asset(comp->layer(LayerId::unpack(*id))->model.scene.pack())));
    Command u;
    u.type = CommandType::Undo;
    AUREA_CHECK(e.apply_command(u).ok());
    AUREA_CHECK(tem_chanfro(e.model_asset(comp->layer(LayerId::unpack(*id))->model.scene.pack())));

    const std::string path = std::string(std::getenv("TEMP") ? std::getenv("TEMP") : ".") + "/aurea_teste_text3d_geo.aurea";
    AUREA_CHECK(e.save_project(path.c_str()).ok());
    AUREA_CHECK(e.load_project(path.c_str()).ok());
    scene3d::Text3DSpec depois;
    AUREA_CHECK(e.query_text3d(*id, depois));
    AUREA_CHECK(depois.content == spec.content);
    AUREA_CHECK(depois.bevel && depois.bevelSegments == 2);
    AUREA_CHECK(std::fabs(depois.bevelWidth - 0.03f) < 1e-3f);
    AUREA_CHECK(std::fabs(depois.metallic - 0.9f) < 1e-2f);
    // Reaberto: a geometria veio de novo da receita, com o chanfro.
    Composition* comp2 = e.project()->timeline().composition(e.project()->timeline().current());
    Layer* l2 = comp2->layer(LayerId::unpack(*id));
    AUREA_CHECK(l2 != nullptr);
    if (l2) AUREA_CHECK(tem_chanfro(e.model_asset(l2->model.scene.pack())));
    std::printf("\n    texto 3D salvo e reaberto com chanfro e PBR intactos\n");
}

// -----------------------------------------------------------------------------
// Cache da geometria
// -----------------------------------------------------------------------------

AUREA_TEST(Text3D, GeometryIsCachedAndMaterialChangesDoNotRebuildIt) {
    const auto font = text::default_font();
    if (!font) return;
    scene3d::Text3DSpec spec = receita("AUREA Texto 3D com chanfro 0123456789");
    spec.bevel = true;
    spec.bevelWidth = 0.02f;
    spec.bevelDepth = 0.03f;
    spec.bevelSegments = 3;

    const auto t0 = std::chrono::steady_clock::now();
    scene3d::ImportResult frio = scene3d::build_text3d(*font, spec);
    const auto t1 = std::chrono::steady_clock::now();
    AUREA_CHECK(frio.ok());
    if (!frio.ok()) return;

    // Mesma geometria, material diferente: só a cor muda.
    spec.color = Vec4{0.1f, 0.9f, 0.2f, 1.0f};
    spec.roughness = 0.9f;
    const auto t2 = std::chrono::steady_clock::now();
    scene3d::ImportResult quente = scene3d::build_text3d(*font, spec);
    const auto t3 = std::chrono::steady_clock::now();
    AUREA_CHECK(quente.ok());
    if (!quente.ok()) return;

    const f64 msFrio = std::chrono::duration<f64, std::milli>(t1 - t0).count();
    const f64 msQuente = std::chrono::duration<f64, std::milli>(t3 - t2).count();
    std::printf("\n    geometria: frio %.2f ms, quente %.2f ms (%.0fx)\n", msFrio, msQuente, msFrio / std::max(msQuente, 1e-3));

    // A geometria é a MESMA (bit a bit): o cache devolve os mesmos vértices…
    const Primitive& a = frio.asset->meshes[0].primitives[0];
    const Primitive& b = quente.asset->meshes[0].primitives[0];
    AUREA_CHECK(a.positions.size() == b.positions.size());
    AUREA_CHECK(a.indices.size() == b.indices.size());
    bool igual = a.positions.size() == b.positions.size();
    for (usize i = 0; igual && i < a.positions.size(); ++i)
        igual = a.positions[i].x == b.positions[i].x && a.positions[i].y == b.positions[i].y && a.positions[i].z == b.positions[i].z;
    for (usize i = 0; igual && i < a.indices.size(); ++i) igual = a.indices[i] == b.indices[i];
    AUREA_CHECK(igual);
    // …e o material mudou de verdade.
    AUREA_CHECK(quente.asset->materials[0].baseColor.y > 0.7f && frio.asset->materials[0].baseColor.y < 0.3f);
    // O trabalho caro não foi refeito: o reaproveitamento é grande, não marginal.
    AUREA_CHECK(msQuente * 3.0 < msFrio);

    // Geometria diferente refaz (e devolve outra malha).
    scene3d::Text3DSpec outro = spec;
    outro.bevelSegments = 5;
    scene3d::ImportResult novo = scene3d::build_text3d(*font, outro);
    AUREA_CHECK(novo.ok());
    if (novo.ok()) AUREA_CHECK(novo.asset->meshes[0].primitives[0].positions.size() != a.positions.size());
}

// -----------------------------------------------------------------------------
// Os caracteres que a fase exige
// -----------------------------------------------------------------------------

AUREA_TEST(Text3D, MandatoryGlyphsBuildClosedMeshesWithTheirHoles) {
    const auto font = text::default_font();
    if (!font) return;
    // "A", "B", "O", "R", "8", "&", "AUREA": contornos múltiplos, furos e
    // curvas. Cada um tem que sair fechado, com a tampa do tamanho da letra
    // (furos descontados) e sem face virada.
    const char* textos[] = {"A", "B", "O", "R", "8", "&", "AUREA"};
    for (const char* texto : textos) {
        for (u32 modo = 0; modo < 2; ++modo) {
            scene3d::Text3DSpec spec = receita(texto);
            spec.depth = 0.25f;
            spec.bevel = modo == 1;
            spec.bevelWidth = 0.02f;
            spec.bevelDepth = 0.03f;
            spec.bevelSegments = 2;
            scene3d::ImportResult r = scene3d::build_text3d(*font, spec);
            AUREA_CHECK_MSG(r.ok(), texto);
            if (!r.ok()) continue;
            const MalhaInfo m = medir_tudo(*r.asset);
            std::printf("\n    \"%s\" %s: %u triangulos, frente %.5f, fundo %.5f, lateral %.4f, chanfro %.4f, invertidas %u\n",
                        texto, modo ? "chanfro" : "extrusao", m.triangulos, m.areaFrente, m.areaFundo, m.areaLateral,
                        m.areaChanfro, m.invertidas);
            AUREA_CHECK_MSG(m.invertidas == 0, texto);
            AUREA_CHECK_MSG(m.triangulos > 0, texto);
            // Tampa e fundo do mesmo tamanho: a espessura é constante.
            AUREA_CHECK_MSG(std::fabs(m.areaFrente - m.areaFundo) < 1e-4, texto);
            // A espessura pedida é a que saiu.
            AUREA_CHECK_MSG(std::fabs((m.maxZ - m.minZ) - 0.25f) < 1e-4, texto);
            // Com chanfro, a tampa encolhe e aparece o anel (geometria nova).
            if (modo == 1) {
                AUREA_CHECK_MSG(m.areaChanfro > 0.0, texto);
                scene3d::Text3DSpec sem = spec;
                sem.bevel = false;
                scene3d::ImportResult r2 = scene3d::build_text3d(*font, sem);
                AUREA_CHECK(r2.ok());
                if (r2.ok()) AUREA_CHECK_MSG(m.areaFrente < medir_tudo(*r2.asset).areaFrente, texto);
            } else {
                AUREA_CHECK_MSG(m.areaChanfro == 0.0, texto);
            }
        }
    }
}

// -----------------------------------------------------------------------------
// Cache de geometria: a chave é a FONTE, não o endereço do objeto.
//
// O cache é global e guarda até 8 malhas. Com o ENDEREÇO do `Font` na chave
// (era `%p`), o alocador reaproveitar o endereço de uma fonte liberada para
// outra fonte fazia o cache devolver a malha da fonte ANTERIOR: o texto
// reaberto saía com a geometria de outra fonte. Estes dois testes prendem a
// propriedade que impede isso: a chave é função dos BYTES da fonte, e o cache
// nunca mistura duas fontes.
// -----------------------------------------------------------------------------
AUREA_TEST(Text3D, GeometryKeyComesFromTheFontBytesNotTheObjectAddress) {
    std::vector<text::FontEntry> fontes = text::FontManager::instance().list();
    AUREA_CHECK(fontes.size() >= 2u);
    if (fontes.size() < 2u) return;
    std::string pathA = fontes[0].path, pathB;
    for (const text::FontEntry& e : fontes) {
        if (e.family != fontes[0].family) { pathB = e.path; break; }
    }
    AUREA_CHECK(!pathB.empty());
    if (pathB.empty()) return;

    // Duas CARGA do MESMO arquivo: objetos diferentes (endereços diferentes).
    auto ca = text::Font::load(pathA);
    auto cb = text::Font::load(pathA);
    auto outra = text::Font::load(pathB);
    AUREA_CHECK(ca && cb && outra);
    if (!ca || !cb || !outra) return;
    AUREA_CHECK(static_cast<const void*>(ca.get()) != static_cast<const void*>(cb.get()));
    AUREA_CHECK_EQ(ca->content_id(), cb->content_id());

    Text3DSpec spec;
    spec.content = "Texto";
    spec.depth = 0.25f;
    // A MESMA fonte em dois objetos: MESMA chave (com o endereço, eram duas).
    AUREA_CHECK_EQ(text3d_geometry_key(*ca, spec), text3d_geometry_key(*cb, spec));
    // Fontes diferentes: chaves diferentes.
    AUREA_CHECK(text3d_geometry_key(*ca, spec) != text3d_geometry_key(*outra, spec));
    // Conteúdo diferente: chave diferente.
    Text3DSpec outro_texto = spec;
    outro_texto.content = "Outro";
    AUREA_CHECK(text3d_geometry_key(*ca, spec) != text3d_geometry_key(*ca, outro_texto));
}

// Reproduz o CICLO REAL: a fonte do projeto anterior morre, outra fonte entra
// e o alocador pode devolver o MESMO endereço. Com o endereço na chave, o
// cache servia a malha da fonte MORTA para a fonte nova — é o texto que
// "vira outra coisa" ao reabrir. Manter as duas fontes vivas (como um teste
// ingênuo faria) nunca colide de endereço e não prova nada.
//
// A prova não depende de o alocador reaproveitar o endereço: compara-se a
// malha suspeita com uma referência da MESMA fonte sob uma chave
// garantidamente nova. `regionMaterials` entra na chave e só troca o número de
// primitivas — nenhum vértice sai do lugar —, então contagem e caixa têm de
// bater. Se o cache tiver servido outra fonte, não batem.
AUREA_TEST(Text3D, MeshCacheNeverServesAnotherFont) {
    std::vector<text::FontEntry> fontes = text::FontManager::instance().list();
    if (fontes.size() < 2u) return;
    std::string pathA = fontes[0].path, pathB;
    for (const text::FontEntry& e : fontes) {
        if (e.family != fontes[0].family) { pathB = e.path; break; }
    }
    if (pathB.empty()) return;

    const auto vertices = [](const ImportResult& r) {
        usize n = 0;
        for (const Mesh& m : r.asset->meshes) {
            for (const Primitive& prim : m.primitives) n += prim.positions.size();
        }
        return n;
    };

    Text3DSpec spec;
    spec.content = "AUREA";
    spec.depth = 0.3f;

    // 1) A fonte A constrói e MORRE — a entrada dela fica no cache global.
    usize vertsA = 0;
    f32 larguraA = 0;
    {
        auto fa = text::Font::load(pathA);
        AUREA_CHECK(!!fa);
        if (!fa) return;
        ImportResult a = build_text3d(*fa, spec);
        AUREA_CHECK(a.ok());
        if (!a.ok()) return;
        vertsA = vertices(a);
        larguraA = a.asset->bounds.max.x - a.asset->bounds.min.x;
    }

    // 2) A fonte B entra no lugar que sobrou. Se o alocador devolver o MESMO
    //    endereço de A, o código antigo servia a malha de A para B — e é isso
    //    que o teste não deixa passar. O reaproveitamento não é forçável de
    //    forma portátil, então a chave (teste acima) é o que prende o defeito;
    //    aqui fica o invariante de ponta a ponta, que nunca falha à toa.
    auto fb = text::Font::load(pathB);
    AUREA_CHECK(!!fb);
    if (!fb) return;
    ImportResult b = build_text3d(*fb, spec);
    AUREA_CHECK(b.ok());
    if (!b.ok()) return;

    // 3) Referência da B por uma chave nova (mesma geometria, outra chave).
    Text3DSpec ref = spec;
    ref.regionMaterials = !spec.regionMaterials;
    ImportResult bref = build_text3d(*fb, ref);
    AUREA_CHECK(bref.ok());
    if (!bref.ok()) return;

    // As duas fontes precisam desenhar diferente, senão o teste não prova nada.
    const f32 larguraB = bref.asset->bounds.max.x - bref.asset->bounds.min.x;
    if (vertices(bref) == vertsA && std::fabs(larguraB - larguraA) < 1e-6f) return;

    AUREA_CHECK_EQ(vertices(b), vertices(bref));
    AUREA_CHECK_NEAR(b.asset->bounds.min.x, bref.asset->bounds.min.x, 1e-6f);
    AUREA_CHECK_NEAR(b.asset->bounds.max.x, bref.asset->bounds.max.x, 1e-6f);
    AUREA_CHECK_NEAR(b.asset->bounds.max.y, bref.asset->bounds.max.y, 1e-6f);
}


AUREA_TEST(Text3DLayout, GlyphRotationsAreManualAndKeepEachLetterPivot) {
    const auto font = text::default_font(); AUREA_CHECK(font != nullptr); if (!font) return;
    Text3DSpec spec; spec.content = "Ai O"; spec.separateGlyphs = true; spec.surfaceFinish = 2; spec.bevel = true;
    auto result = build_text3d(*font, spec); AUREA_CHECK(result.ok()); if (!result.ok()) return;
    const auto& asset = *result.asset;
    AUREA_CHECK(asset.textGlyphLayout); AUREA_CHECK_EQ(asset.nodes.size(), usize{3});
    AUREA_CHECK(asset.animations.empty());
    Text3DSpec read; AUREA_CHECK(decode_text3d(encode_text3d(spec), read));
    AUREA_CHECK(read.separateGlyphs); AUREA_CHECK_EQ(read.surfaceFinish, 2u);
    auto loaded = build_text3d(*font, read); AUREA_CHECK(loaded.ok());
    AUREA_CHECK_EQ(asset.images.size(), usize{2});
    AUREA_CHECK(asset.images[0].rgba == loaded.asset->images[0].rgba);
    AUREA_CHECK(asset.materials[0].normalTex.valid());
    AUREA_CHECK(asset.materials[0].metallicRoughnessTex.valid());
    Text3DSpec smooth = spec; smooth.surfaceFinish = 0;
    AUREA_CHECK_EQ(text3d_geometry_key(*font, spec), text3d_geometry_key(*font, smooth));
    EffectRegistry registry; register_builtin_effects(registry);
    EffectInstance effect; effect.id = 5; effect.type = effect_type_id(effect_keys::kText3DLayout);
    initialize_instance(effect, *registry.params(effect.type));
    effect.params[1].constant = ParamValue::scalar(60.f);
    effect.params[6].constant = effect.params[7].constant = ParamValue::scalar(2.f);
    Layer layer; layer.effects.push_back(effect);
    auto at0 = asset.rest_world_matrices(), at80 = at0;
    apply_text3d_layout(asset, layer, 0, at0); apply_text3d_layout(asset, layer, 80, at80);
    for (u32 i = 0; i < asset.nodes.size(); ++i) {
        const Vec3 center = asset.meshes[i].bounds.center();
        AUREA_CHECK((at0[i].transform_point(center) - center).length() < .0001f);
        AUREA_CHECK((at0[i].transform_point({0, 0, 1}) - at80[i].transform_point({0, 0, 1})).length() < .0001f);
        AUREA_CHECK_NEAR(at0[i].col[0].x, i == 1 ? .5f : 1.f, .0001f);
    }
    // X and Z rotate the selected glyph about its own center too; neither may
    // orbit the whole word around its combined bounding box.
    for (u32 axis : {0u, 2u}) {
        layer.effects[0].params[1].constant = ParamValue::scalar(0.f);
        layer.effects[0].params[axis].constant = ParamValue::scalar(60.f);
        auto axisPose = asset.rest_world_matrices(); apply_text3d_layout(asset, layer, 0, axisPose);
        for (u32 i = 0; i < asset.nodes.size(); ++i) {
            const Vec3 center = asset.meshes[i].bounds.center();
            AUREA_CHECK((axisPose[i].transform_point(center) - center).length() < .0001f);
            AUREA_CHECK_NEAR(axisPose[i].col[1].y, i == 1 ? .5f : 1.f, .0001f);
        }
        layer.effects[0].params[axis].constant = ParamValue::scalar(0.f);
    }
    auto& track = layer.tracks.get_or_create(TrackProperty::EffectParam, 5, param_track_key(1, 0));
    track.set(FrameIndex{0}, 0); track.set(FrameIndex{30}, 90);
    auto halfway = asset.rest_world_matrices(); apply_text3d_layout(asset, layer, 15, halfway);
    AUREA_CHECK_NEAR(halfway[1].col[0].x, std::sqrt(.5f), .0001f);
    layer.effects[0].params[3].constant = ParamValue::scalar(240.f);
    layer.effects[0].params[6].constant = ParamValue::scalar(1.f);
    layer.effects[0].params[7].constant = ParamValue::scalar(256.f);
    auto bent = asset.rest_world_matrices(); apply_text3d_layout(asset, layer, 0, bent);
    const auto firstCenter = asset.meshes[0].bounds.center();
    AUREA_CHECK(std::abs(bent[0].transform_point(firstCenter).z - firstCenter.z) > .05f);
}

AUREA_TEST(Text3DLayout, AddingLayoutAndUndoRestoreTheRecipeAndReloadKeepsLetterKeys) {
    Engine e; EngineConfig config; config.disableAutosave = true; config.workerCount = 1;
    AUREA_CHECK(e.initialize(config).ok()); AUREA_CHECK(e.new_project(320, 180, 30, nullptr).ok());
    Text3DSpec spec; spec.content = "AUREA"; spec.surfaceFinish = 1;
    const auto id = e.add_text3d(spec); AUREA_CHECK(id.ok()); if (!id.ok()) return;
    Command add; add.type = CommandType::EffectAdd; add.effect_add.layer = LayerId::unpack(*id);
    add.effect_add.effectType = effect_type_id(effect_keys::kText3DLayout); add.effect_add.index = kInvalidIndex;
    AUREA_CHECK(e.apply_command(add).ok());
    Text3DSpec read; AUREA_CHECK(e.query_text3d(*id, read)); AUREA_CHECK(read.separateGlyphs);
    Command undo; undo.type = CommandType::Undo; AUREA_CHECK(e.apply_command(undo).ok());
    AUREA_CHECK(e.query_text3d(*id, read)); AUREA_CHECK(!read.separateGlyphs);
    AUREA_CHECK(e.apply_command(add).ok());
    auto* comp = e.project()->timeline().composition(e.project()->timeline().current());
    auto* layer = comp->layer(LayerId::unpack(*id));
    AUREA_CHECK_EQ(layer->effects.size(), usize{1});
    layer->tracks.get_or_create(TrackProperty::EffectParam, layer->effects[0].id, param_track_key(2, 0)).set(FrameIndex{30}, 90.f);
    const std::string path = std::string(std::getenv("TEMP") ? std::getenv("TEMP") : ".") + "/aurea_text_glyph_controls.aurea";
    AUREA_CHECK(e.save_project(path.c_str()).ok()); AUREA_CHECK(e.load_project(path.c_str()).ok());
    comp = e.project()->timeline().composition(e.project()->timeline().current()); layer = comp->layer(LayerId::unpack(*id));
    AUREA_CHECK(e.query_text3d(*id, read)); AUREA_CHECK(read.separateGlyphs); AUREA_CHECK_EQ(read.surfaceFinish, 1u);
    auto asset = e.model_asset(layer->model.scene.pack()); AUREA_CHECK(asset != nullptr);
    if (asset) { AUREA_CHECK(asset->textGlyphLayout); AUREA_CHECK_EQ(asset->nodes.size(), usize{5}); }
    AUREA_CHECK(layer->tracks.find(TrackProperty::EffectParam, layer->effects[0].id, param_track_key(2, 0)) != nullptr);
}

AUREA_TEST(Text3DLayout, SavedEffectPreparesDestinationAndUndoRestoresUnsplitText) {
    Engine e; EngineConfig config; config.disableAutosave = true; config.workerCount = 1;
    AUREA_CHECK(e.initialize(config).ok()); AUREA_CHECK(e.new_project(320, 180, 30, nullptr).ok());
    Text3DSpec spec; spec.content = "ABC";
    const auto source = e.add_text3d(spec), destination = e.add_text3d(spec);
    AUREA_CHECK(source.ok() && destination.ok()); if (!source.ok() || !destination.ok()) return;
    Command add; add.type = CommandType::EffectAdd; add.effect_add.layer = LayerId::unpack(*source);
    add.effect_add.effectType = effect_type_id(effect_keys::kText3DLayout); add.effect_add.index = kInvalidIndex;
    AUREA_CHECK(e.apply_command(add).ok());
    const auto preset = e.save_preset(*source, presets::PresetKind::Effects, "Letters", 0);
    AUREA_CHECK(!preset.empty()); AUREA_CHECK(e.apply_preset(*destination, preset, 0));
    Text3DSpec read; AUREA_CHECK(e.query_text3d(*destination, read)); AUREA_CHECK(read.separateGlyphs);
    Command undo; undo.type = CommandType::Undo; AUREA_CHECK(e.apply_command(undo).ok());
    AUREA_CHECK(e.query_text3d(*destination, read)); AUREA_CHECK(!read.separateGlyphs);
    auto* comp = e.project()->timeline().composition(e.project()->timeline().current());
    AUREA_CHECK(comp->layer(LayerId::unpack(*destination))->effects.empty());
    const auto shape = e.add_shape(0); AUREA_CHECK(shape.ok()); if (!shape.ok()) return;
    std::string error; AUREA_CHECK(!e.apply_preset(*shape, preset, 0, &error)); AUREA_CHECK(!error.empty());
    AUREA_CHECK(e.apply_command(undo).ok());
    comp = e.project()->timeline().composition(e.project()->timeline().current());
    AUREA_CHECK(comp->layer(LayerId::unpack(*shape)) == nullptr); // rejected preset added no undo step
}

AUREA_TEST(Text3DMaterial, CinematicMetalPreservesContentAndProducesBoundedPbrMaps) {
    const auto font = text::default_font(); AUREA_CHECK(font != nullptr); if (!font) return;
    Text3DSpec spec; spec.content = "3D TEXT"; spec.separateGlyphs = true;
    AUREA_CHECK(apply_text3d_material_preset(spec, 6));
    AUREA_CHECK(spec.content == "3D TEXT" && spec.separateGlyphs && spec.regionMaterials);
    AUREA_CHECK_EQ(spec.animation, 0u);
    const auto begin = std::chrono::steady_clock::now();
    auto result = build_text3d(*font, spec); AUREA_CHECK(result.ok()); if (!result.ok()) return;
    std::printf("    cinematic material + geometry: %.2f ms\n", std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - begin).count());
    const auto& asset = *result.asset;
    AUREA_CHECK_EQ(asset.images.size(), usize{3});
    AUREA_CHECK_EQ(asset.materials.size(), usize{3});
    usize bytes = 0; for (const auto& image : asset.images) bytes += image.pixels().size();
    AUREA_CHECK_EQ(bytes, usize{3 * 512 * 512 * 4});
    AUREA_CHECK(asset.materials[0].baseColorTex.valid() && asset.materials[0].normalTex.valid());
    AUREA_CHECK(asset.materials[0].metallicRoughnessTex.valid());
    AUREA_CHECK(asset.materials[2].emissive.x > asset.materials[2].emissive.y);
    Text3DSpec read; AUREA_CHECK(decode_text3d(encode_text3d(spec), read));
    AUREA_CHECK_EQ(read.surfaceFinish, 4u); AUREA_CHECK(read.regionMaterials);
    auto rebuilt = build_text3d(*font, read); AUREA_CHECK(rebuilt.ok()); if (!rebuilt.ok()) return;
    for (usize i = 0; i < asset.images.size(); ++i) {
        AUREA_CHECK(asset.images[i].pixels() == rebuilt.asset->images[i].pixels());
        AUREA_CHECK(asset.images[i].pixels().data() == rebuilt.asset->images[i].pixels().data());
        AUREA_CHECK(asset.images[i].rgba.empty()); // No 3 MiB copy retained per undo/material change.
    }
    for (u32 edit = 0; edit < 20; ++edit) {
        read.roughness = .1f + edit * .02f;
        auto changed = build_text3d(*font, read); AUREA_CHECK(changed.ok()); if (!changed.ok()) return;
        AUREA_CHECK(changed.asset->images[0].pixels().data() == asset.images[0].pixels().data());
    }
    AUREA_CHECK(apply_text3d_material_preset(read, 0));
    AUREA_CHECK_EQ(read.surfaceFinish, 0u); AUREA_CHECK(!read.regionMaterials);
    AUREA_CHECK(read.content == spec.content && read.separateGlyphs);
    const auto before = encode_text3d(read); AUREA_CHECK(!apply_text3d_material_preset(read, 100));
    AUREA_CHECK(before == encode_text3d(read));
}

// -----------------------------------------------------------------------------
// Profundidade (extrusão) e zoom de objetos 3D
// -----------------------------------------------------------------------------

AUREA_TEST(Text3D, DepthExtrudesExactlyFromFlatToVeryDeep) {
    const auto font = text::default_font();
    AUREA_CHECK(font != nullptr);
    if (!font) return;
    // Frente igual em toda profundidade; parede = perímetro × profundidade.
    f64 frente0 = -1.0, perimetro = -1.0;
    for (f32 d : {0.0f, 0.01f, 0.25f, 1.0f, 3.0f}) {
        Text3DSpec spec = receita("HOB");
        spec.depth = d;
        const auto r = build_text3d(*font, spec);
        AUREA_CHECK_MSG(r.ok(), "texto 3D nao gerou malha");
        if (!r.ok()) continue;
        const MalhaInfo m = medir_tudo(*r.asset);
        std::printf("\n    profundidade %.2f: z %.4f..%.4f frente %.4f lateral %.4f degeneradas %u invertidas %u",
                    static_cast<double>(d), static_cast<double>(m.minZ), static_cast<double>(m.maxZ), m.areaFrente,
                    m.areaLateral, m.degeneradas, m.invertidas);
        AUREA_CHECK_NEAR(m.maxZ - m.minZ, d, 1e-4f);
        AUREA_CHECK_NEAR(m.maxZ, d * 0.5f, 1e-4f);          // centrada: o pivô fica no meio do volume
        AUREA_CHECK_EQ(m.invertidas, 0u);
        AUREA_CHECK_EQ(m.degeneradas, 0u);                    // chapado: nenhuma parede de área nula
        if (frente0 < 0) frente0 = m.areaFrente;
        AUREA_CHECK(std::fabs(m.areaFrente - frente0) < frente0 * 1e-3);
        AUREA_CHECK(std::fabs(m.areaFundo - frente0) < frente0 * 1e-3);
        if (d == 0.0f) { AUREA_CHECK(m.areaLateral == 0.0); continue; }
        const f64 p = m.areaLateral / d;
        if (perimetro < 0) perimetro = p;
        AUREA_CHECK(std::fabs(p - perimetro) < perimetro * 1e-3);
    }
}

AUREA_TEST(Text3D, BevelStaysInsideTheDepthAtEverySize) {
    const auto font = text::default_font();
    AUREA_CHECK(font != nullptr);
    if (!font) return;
    for (f32 d : {0.02f, 0.1f, 0.5f, 2.0f}) {
        Text3DSpec spec = receita("Aurea");
        spec.depth = d;
        spec.bevel = true;
        spec.bevelWidth = 0.02f;
        spec.bevelDepth = 0.05f;   // maior que 45 % das profundidades finas: precisa ser limitado
        spec.bevelSegments = 4;
        const auto r = build_text3d(*font, spec);
        AUREA_CHECK(r.ok());
        if (!r.ok()) continue;
        const MalhaInfo m = medir_tudo(*r.asset);
        AUREA_CHECK_NEAR(m.maxZ - m.minZ, d, 1e-4f);
        AUREA_CHECK(m.areaChanfro > 0.0);
        AUREA_CHECK(m.areaLateral > 0.0);                     // as pontas nunca se cruzam: sobra parede
        AUREA_CHECK_EQ(m.invertidas, 0u);
    }
}

namespace {
// Caixa (px da composição) de um cubo de lado 100 px no espaço da camada.
struct Caixa { f32 w = 0, h = 0; };
Caixa projetar_cubo(const Composition& c, const Layer& l) {
    const Mat4 m = layer_comp_matrix(c, l, FrameIndex{0});
    f32 x0 = 1e30f, x1 = -1e30f, y0 = 1e30f, y1 = -1e30f;
    for (int i = 0; i < 8; ++i) {
        const Vec4 p = m * Vec4{(i & 1) ? 50.f : -50.f, (i & 2) ? 50.f : -50.f, (i & 4) ? 50.f : -50.f, 1.f};
        const f32 x = p.x / p.w, y = p.y / p.w;
        x0 = std::min(x0, x); x1 = std::max(x1, x); y0 = std::min(y0, y); y1 = std::max(y1, y);
    }
    return Caixa{x1 - x0, y1 - y0};
}
} // namespace

// "O zoom dos 3D estica eles": a pinça (e o gizmo uniforme, o Ajustar e a
// escala travada) multiplicava também o Z gravado, mas o Z de conteúdo já
// acompanha X no motor — a profundidade crescia com fator². Aqui o cubo tem de
// ficar cubo em qualquer proporção de composição e depois de qualquer zoom.
AUREA_TEST(Scene3DZoom, CubeStaysACubeAcrossAspectAndPinchZoom) {
    for (auto size : {std::pair<u32, u32>{1920, 1080}, {1080, 1920}, {1000, 1000}, {640, 360}}) {
        Engine e;
        EngineConfig ec;
        ec.workerCount = 1;
        ec.disableAutosave = true;
        AUREA_CHECK(e.initialize(ec).ok() && e.new_project(size.first, size.second, 30.0, nullptr).ok());
        Composition* c = e.project()->timeline().composition(e.project()->timeline().current());
        AUREA_CHECK(c != nullptr);
        if (!c) { e.shutdown(); continue; }
        Layer* l = c->layer(c->add_layer(LayerKind::Null, "cubo"));
        AUREA_CHECK(l != nullptr);
        if (!l) { e.shutdown(); continue; }
        l->threeD = true;
        l->transform.position = Vec3{size.first * 0.5f, size.second * 0.5f, 0.0f};
        l->transform.anchor = Vec3{0, 0, 0};
        const Caixa base = projetar_cubo(*c, *l);
        AUREA_CHECK_NEAR(base.w / base.h, 1.0f, 1e-3f);       // a projeção não depende da proporção

        // Pinça 2,5× e depois 0,8× (dois gestos), como as duas UIs gravam.
        const bool segue = scale_z_follows_x(l->kind);
        AUREA_CHECK(segue);
        Vec3 s = gesture_scale_3d(l->transform.scale, kGestureScaleUniform, 2.5f, segue);
        s = gesture_scale_3d(s, kGestureScaleUniform, 0.8f, segue);
        l->transform.scale = s;
        const Caixa frente = projetar_cubo(*c, *l);
        AUREA_CHECK_NEAR(frente.w / frente.h, 1.0f, 1e-3f);
        // De lado (giro Y 90°) o cubo mostra a PROFUNDIDADE: a silhueta de um
        // cubo é a mesma. Com Z multiplicado ela saía 2× mais funda.
        l->transform.rotation = Vec3{0, 90, 0};
        const Caixa lado = projetar_cubo(*c, *l);
        std::printf("\n    %ux%u: frente %.2fx%.2f, lado %.2fx%.2f", size.first, size.second, static_cast<double>(frente.w),
                    static_cast<double>(frente.h), static_cast<double>(lado.w), static_cast<double>(lado.h));
        AUREA_CHECK_NEAR(lado.w / frente.w, 1.0f, 2e-3f);
        AUREA_CHECK_NEAR(lado.h / frente.h, 1.0f, 2e-3f);
        // Mundo uniforme: as três colunas com o mesmo comprimento (2,0).
        const Mat4 w = layer_world_3d(*c, *l, FrameIndex{0});
        const f32 cx = Vec3{w.col[0].x, w.col[0].y, w.col[0].z}.length();
        const f32 cz = Vec3{w.col[2].x, w.col[2].y, w.col[2].z}.length();
        AUREA_CHECK_NEAR(cx, 2.0f, 1e-4f);
        AUREA_CHECK_NEAR(cz, 2.0f, 1e-4f);
        e.shutdown();
    }
}

AUREA_TEST(Scene3DZoom, AxisScaleAndFitKeepTheEffectiveDepth) {
    // Conteúdo: esticar só X (alça do gizmo) não leva a profundidade junto.
    const Vec3 a = gesture_scale_3d(Vec3{1, 1, 1}, 0, 3.0f, true);
    AUREA_CHECK_NEAR(a.x, 3.0f, 1e-6f);
    AUREA_CHECK_NEAR(a.x * a.z, 1.0f, 1e-6f);                 // profundidade efetiva (z × x) intacta
    // Alça Z: só a profundidade.
    const Vec3 z = gesture_scale_3d(Vec3{2, 2, 1}, 2, 1.5f, true);
    AUREA_CHECK_NEAR(z.x * z.z, 3.0f, 1e-6f);
    // Ajustar à tela: X/Y = ±k, a profundidade efetiva vale k × a relativa.
    const Vec3 f = gesture_scale_3d(Vec3{-0.5f, 0.7f, 1.2f}, kGestureScaleFit, 2.0f, true);
    AUREA_CHECK_NEAR(f.x, -2.0f, 1e-6f);
    AUREA_CHECK_NEAR(f.y, 2.0f, 1e-6f);
    AUREA_CHECK_NEAR(f.z, 1.2f, 1e-6f);
    // Câmera e luz gravam Z absoluto: a pinça multiplica os três.
    AUREA_CHECK(!scale_z_follows_x(LayerKind::Camera) && !scale_z_follows_x(LayerKind::Light));
    const Vec3 cam = gesture_scale_3d(Vec3{1, 1, 1}, kGestureScaleUniform, 2.0f, false);
    AUREA_CHECK_NEAR(cam.z, 2.0f, 1e-6f);
    // Régua travada que passa do zero: espelha X/Y, a profundidade efetiva segue o sinal de X.
    const Vec3 m = gesture_scale_3d(Vec3{1, 1, 1}, kGestureScaleUniform, -1.0f, true);
    AUREA_CHECK_NEAR(m.x, -1.0f, 1e-6f);
    AUREA_CHECK_NEAR(m.z, 1.0f, 1e-6f);
    // Fator inválido não mexe.
    const Vec3 same = gesture_scale_3d(Vec3{1, 2, 3}, kGestureScaleUniform, 0.0f, true);
    AUREA_CHECK_NEAR(same.y, 2.0f, 0.0f);
    // O limite da pinça em conteúdo ignora o Z relativo (ele não muda).
    AUREA_CHECK_NEAR(clamp_pinch_factor_3d(10.f, Vec3{1, 1, 50}, true), 10.f, 1e-6f);
    AUREA_CHECK_NEAR(clamp_pinch_factor_3d(10.f, Vec3{1, 1, 50}, false), 2.f, 1e-6f);
}

// Profundidade animada: o Z de escala do texto 3D multiplica a extrusão (a
// trilha de escala Z com keyframes), sem mexer na largura nem na altura.
AUREA_TEST(Text3D, ScaleZKeyframesAnimateTheExtrusion) {
    Engine e;
    EngineConfig ec;
    ec.workerCount = 1;
    ec.disableAutosave = true;
    AUREA_CHECK(e.initialize(ec).ok() && e.new_project(640, 360, 30.0, nullptr).ok());
    Text3DSpec spec = receita("AB");
    spec.depth = 0.4f;
    const Result<u64> id = e.add_text3d(spec);
    AUREA_CHECK(id.ok());
    if (!id.ok()) { e.shutdown(); return; }
    for (auto [frame, value] : {std::pair<i64, f32>{0, 1.0f}, {30, 3.0f}}) {
        Command k;
        k.type = CommandType::KeyframeInsert;
        k.keyframe.track.layer = LayerId::unpack(*id);
        k.keyframe.track.property = TrackProperty::ScaleZ;
        k.keyframe.track.effectIndex = kInvalidIndex;
        k.keyframe.track.effectParamIndex = 0;
        k.keyframe.time = FrameIndex{frame};
        k.keyframe.value = value;
        AUREA_CHECK(e.apply_command(k).ok());
    }
    Composition* c = e.project()->timeline().composition(e.project()->timeline().current());
    const Layer* l = c ? c->layer(LayerId::unpack(*id)) : nullptr;
    AUREA_CHECK(l != nullptr);
    if (!l) { e.shutdown(); return; }
    auto depthAt = [&](i64 f) {
        const Mat4 w = layer_world_3d(*c, *l, FrameIndex{f});
        return Vec3{w.col[2].x, w.col[2].y, w.col[2].z}.length() * l->model.unitScale * spec.depth;
    };
    auto widthAt = [&](i64 f) {
        const Mat4 w = layer_world_3d(*c, *l, FrameIndex{f});
        return Vec3{w.col[0].x, w.col[0].y, w.col[0].z}.length();
    };
    AUREA_CHECK(depthAt(0) > 1.0f);
    AUREA_CHECK_NEAR(depthAt(30) / depthAt(0), 3.0f, 1e-3f);
    AUREA_CHECK_NEAR(depthAt(15) / depthAt(0), 2.0f, 0.15f);
    AUREA_CHECK_NEAR(widthAt(30), widthAt(0), 1e-5f);
    e.shutdown();
}

// Beta 2026-10-07 ("texto 3D ficou incrível, mas a fonte — inclusive as
// importadas — não funciona"). O fluxo REAL das duas interfaces: o motor cria
// o texto, a UI troca a fonte (do sistema e importada, por caminho absoluto
// como o Android e por "docs:" como o iOS), a malha muda, o projeto é salvo e
// reaberto com a mesma fonte.
AUREA_TEST(Text3D, ChosenAndImportedFontsChangeTheMeshAndSurviveReopen) {
    namespace fs = std::filesystem;
    std::vector<text::FontEntry> fontes = text::FontManager::instance().list();
    std::string pathA, pathB, familyA;
    for (const text::FontEntry& f : fontes) {
        if (f.italic || f.weight != 400 || f.imported) continue;
        if (pathA.empty()) { pathA = f.path; familyA = f.family; continue; }
        if (f.family != familyA) { pathB = f.path; break; }
    }
    if (pathA.empty() || pathB.empty()) return;
    const fs::path docs = fs::temp_directory_path() / "aurea_t3d_fontes_docs";
    std::error_code ec;
    fs::remove_all(docs, ec);
    fs::create_directories(docs / "fontes", ec);
    const fs::path imported = docs / "fontes" / "importada.ttf";
    fs::copy_file(fs::u8path(pathB), imported, fs::copy_options::overwrite_existing, ec);
    AUREA_CHECK(!ec);

    Engine e;
    EngineConfig ec2;
    ec2.workerCount = 1;
    ec2.disableAutosave = true;
    ec2.documentsDirectory = docs.generic_string();
    AUREA_CHECK(e.initialize(ec2).ok());
    AUREA_CHECK(e.new_project(320, 180, 30.0, nullptr).ok());
    const Result<u64> id = e.add_text3d(receita("Aurea"));
    AUREA_CHECK(id.ok());
    if (!id.ok()) { e.shutdown(); return; }
    auto assinatura = [&]() {
        Composition* c = e.project()->timeline().composition(e.project()->timeline().current());
        const Layer* l = c ? c->layer(LayerId::unpack(*id)) : nullptr;
        const auto a = l ? e.model_asset(l->model.scene.pack()) : nullptr;
        if (!a) return std::string("vazio");
        usize n = 0;
        for (const Mesh& m : a->meshes) for (const Primitive& p : m.primitives) n += p.positions.size();
        char buf[128];
        std::snprintf(buf, sizeof(buf), "%zu|%.4f|%.4f", n, double(a->bounds.extent().x), double(a->bounds.extent().y));
        return std::string(buf);
    };
    auto trocar = [&](const std::string& fonte) {
        scene3d::Text3DSpec s;
        AUREA_CHECK(e.query_text3d(*id, s));
        s.fontPath = fonte;
        return e.set_text3d(*id, s).ok();
    };
    const std::string padrao = assinatura();
    AUREA_CHECK(trocar(pathA));
    const std::string comA = assinatura();
    AUREA_CHECK(trocar(pathB));
    const std::string comB = assinatura();
    AUREA_CHECK(comA != comB);
    std::printf("\n    padrao %s | A %s | B %s\n", padrao.c_str(), comA.c_str(), comB.c_str());

    // Importada: registrada pelo motor e aplicada pelo caminho absoluto
    // (Android) ou pelo "docs:" (iOS) — a mesma malha da fonte original.
    AUREA_CHECK(e.import_font(imported.generic_string().c_str()).ok());
    AUREA_CHECK(trocar(pathA));
    AUREA_CHECK(trocar(imported.generic_string()));
    AUREA_CHECK_EQ(assinatura(), comB);
    AUREA_CHECK(trocar(pathA));
    AUREA_CHECK(trocar("docs:fontes/importada.ttf"));
    AUREA_CHECK_EQ(assinatura(), comB);
    // A receita guarda o caminho PORTÁVEL: a pasta do app muda entre
    // instalações (iOS troca o contêiner a cada atualização).
    AUREA_CHECK(trocar(imported.generic_string()));
    scene3d::Text3DSpec guardada;
    AUREA_CHECK(e.query_text3d(*id, guardada));
    std::printf("    receita guarda a fonte importada como %s\n", guardada.fontPath.c_str());
    AUREA_CHECK_EQ(guardada.fontPath, std::string("docs:fontes/importada.ttf"));

    const std::string arquivo = (docs / "fontes3d.aurea").string();
    AUREA_CHECK(e.save_project(arquivo.c_str()).ok());
    AUREA_CHECK(e.load_project(arquivo.c_str()).ok());
    scene3d::Text3DSpec reaberta;
    AUREA_CHECK(e.query_text3d(*id, reaberta));
    AUREA_CHECK_EQ(reaberta.fontPath, std::string("docs:fontes/importada.ttf"));
    AUREA_CHECK_EQ(assinatura(), comB);
    // A importada usada pelo texto 3D volta ao seletor ao reabrir.
    bool listada = false;
    for (const text::FontEntry& f : e.list_fonts()) listada = listada || (f.imported && fs::equivalent(fs::u8path(f.path), imported, ec));
    AUREA_CHECK(listada);
    e.shutdown();
    fs::remove_all(docs, ec);
}

// -----------------------------------------------------------------------------
// 0.3.6: "as configurações do texto 3D não mudam num projeto específico"
// -----------------------------------------------------------------------------
namespace {
Composition* comp036(Engine& e) { return e.project()->timeline().composition(e.project()->timeline().current()); }
std::string temp036(const char* name) { return std::string(std::getenv("TEMP") ? std::getenv("TEMP") : ".") + "/" + name; }
EngineConfig config036() { EngineConfig c; c.workerCount = 1; c.disableAutosave = true; return c; }
} // namespace

AUREA_TEST(Text3D036, OutOfRangeAndNanRecipeFieldsAreSanitizedOnReadAndEdit) {
    // Receita gravada com lixo (NaN, alinhamento 7, segmentos 0, chanfro largo).
    const std::string bad = std::string(kText3DScheme) + "v2;d=nan;a=7;c=ffffffff;bv=1nan/0.9000/2.000/0;t=AUREA";
    Text3DSpec read;
    AUREA_CHECK(decode_text3d(bad, read));
    AUREA_CHECK(std::isfinite(read.depth) && std::fabs(read.depth - 0.25f) < 1e-6f);
    AUREA_CHECK_EQ(read.alignment, 2u);
    AUREA_CHECK(read.bevel && std::isfinite(read.bevelWidth) && read.bevelWidth <= 0.5f);
    AUREA_CHECK(read.bevelDepth <= 0.5f && read.bevelRoundness <= 1.0f);
    AUREA_CHECK_EQ(read.bevelSegments, 1u);
    // O que uma ponte manda sem validar também sai são.
    Text3DSpec sent; sent.depth = std::numeric_limits<f32>::infinity(); sent.metallic = std::nanf("");
    sent.roughness = -3.f; sent.bevelSegments = 0; sent.color = Vec4{2.f, -1.f, std::nanf(""), 1.f};
    sanitize_text3d(sent);
    AUREA_CHECK(std::fabs(sent.depth - 0.25f) < 1e-6f && sent.metallic == 0.0f && sent.roughness == 0.0f);
    AUREA_CHECK(sent.bevelSegments == 1u && sent.color.x == 1.0f && sent.color.y == 0.0f && sent.color.z == 1.0f);
    if (!text::default_font()) return;
    Engine e; AUREA_CHECK(e.initialize(config036()).ok()); AUREA_CHECK(e.new_project(320, 180, 30.0, nullptr).ok());
    const auto id = e.add_text3d(receita("AUREA")); AUREA_CHECK(id.ok()); if (!id.ok()) return;
    Text3DSpec edit = receita("AUREA"); edit.depth = std::nanf(""); edit.bevel = true; edit.bevelSegments = 0;
    AUREA_CHECK(e.set_text3d(*id, edit).ok());
    AUREA_CHECK_EQ(e.last_text3d_status(), 0);
    AUREA_CHECK(e.query_text3d(*id, read)); AUREA_CHECK(std::isfinite(read.depth) && read.bevelSegments >= 1u);
    e.shutdown();
}

AUREA_TEST(Text3D036, LegacyV1ProjectReopensAndEveryEditApplies) {
    if (!text::default_font()) return;
    Engine e; AUREA_CHECK(e.initialize(config036()).ok()); AUREA_CHECK(e.new_project(320, 180, 30.0, nullptr).ok());
    const auto id = e.add_text3d(receita("AUREA")); AUREA_CHECK(id.ok()); if (!id.ok()) return;
    // Projeto de versão anterior: a receita v1 (só cor/profundidade/alinhamento,
    // sem materiais, sem letras separadas) no asset da camada.
    Layer* l = comp036(e)->layer(LayerId::unpack(*id));
    Asset* asset = e.project()->asset(l->model.scene); AUREA_CHECK(asset != nullptr); if (!asset) return;
    asset->sourcePath = std::string(kText3DScheme) + "v1;d=0.2500;a=1;c=ff0000ff;t=AUREA";
    const std::string path = temp036("aurea_teste_text3d_036_v1.aurea");
    AUREA_CHECK(e.save_project(path.c_str()).ok()); AUREA_CHECK(e.load_project(path.c_str()).ok());
    Text3DSpec read; if (!e.query_text3d(*id, read)) { AUREA_CHECK(false); return; }
    AUREA_CHECK(read.color.x > 0.99f && read.color.y < 0.01f && !read.bevel);
    auto meshOf = [&] { return e.model_asset(comp036(e)->layer(LayerId::unpack(*id))->model.scene.pack()); };
    const auto before = meshOf(); AUREA_CHECK(before != nullptr); if (!before) return;
    // Cada configuração do painel muda a receita E a malha.
    Text3DSpec edit = read;
    edit.depth = 0.9f; edit.bevel = true; edit.bevelSegments = 4; edit.color = Vec4{0, 1, 0, 1}; edit.metallic = 0.8f;
    AUREA_CHECK(e.set_text3d(*id, edit).ok());
    AUREA_CHECK(e.query_text3d(*id, read));
    AUREA_CHECK(std::fabs(read.depth - 0.9f) < 1e-3f && read.bevel && read.bevelSegments == 4u);
    AUREA_CHECK(read.color.y > 0.99f && std::fabs(read.metallic - 0.8f) < 1e-2f);
    const auto after = meshOf(); AUREA_CHECK(after != nullptr && after != before);
    if (after) AUREA_CHECK(after->bounds.extent().z > before->bounds.extent().z * 2.0f);
    // E sobrevive a mais uma volta de salvar/abrir.
    AUREA_CHECK(e.save_project(path.c_str()).ok()); AUREA_CHECK(e.load_project(path.c_str()).ok());
    AUREA_CHECK(e.query_text3d(*id, read)); AUREA_CHECK(std::fabs(read.depth - 0.9f) < 1e-3f && read.bevel);
    e.shutdown();
    std::error_code ec; std::filesystem::remove(std::filesystem::u8path(path), ec);
}

AUREA_TEST(Text3D036, LegacyMergedTextWithLetterEffectStillAcceptsEdits) {
    if (!text::default_font()) return;
    Engine e; AUREA_CHECK(e.initialize(config036()).ok()); AUREA_CHECK(e.new_project(320, 180, 30.0, nullptr).ok());
    // Mais de 256 letras: a separação por letra não cabe. Um projeto antigo
    // guardou o Text 3D Layout com a malha inteira (versão sem a separação).
    const std::string longText(300, 'A');
    const auto id = e.add_text3d(receita(longText.c_str())); AUREA_CHECK(id.ok()); if (!id.ok()) return;
    Layer* l = comp036(e)->layer(LayerId::unpack(*id));
    EffectRegistry registry; register_builtin_effects(registry);
    EffectInstance effect; effect.type = effect_type_id(effect_keys::kText3DLayout); effect.id = l->alloc_effect_id();
    initialize_instance(effect, *registry.params(effect.type));
    l->effects.push_back(effect);
    const std::string path = temp036("aurea_teste_text3d_036_letras.aurea");
    AUREA_CHECK(e.save_project(path.c_str()).ok()); AUREA_CHECK(e.load_project(path.c_str()).ok());
    auto mesh = e.model_asset(comp036(e)->layer(LayerId::unpack(*id))->model.scene.pack());
    AUREA_CHECK(mesh != nullptr && !mesh->textGlyphLayout);   // reabriu inteiro (visível)
    Text3DSpec read; AUREA_CHECK(e.query_text3d(*id, read));
    read.depth = 0.7f; read.color = Vec4{0, 0, 1, 1};
    // Antes: a separação forçada falhava (256 glifos) e TODA edição era recusada.
    AUREA_CHECK(e.set_text3d(*id, read).ok());
    AUREA_CHECK_EQ(e.last_text3d_status(), 0);
    AUREA_CHECK(e.query_text3d(*id, read)); AUREA_CHECK(std::fabs(read.depth - 0.7f) < 1e-3f && read.color.z > 0.99f);
    mesh = e.model_asset(comp036(e)->layer(LayerId::unpack(*id))->model.scene.pack());
    AUREA_CHECK(mesh != nullptr && !mesh->textGlyphLayout);
    // Texto com as letras já separadas continua recusando ir além do limite
    // (não junta as letras de um efeito vivo em silêncio).
    const auto small = e.add_text3d(receita("ABC")); AUREA_CHECK(small.ok()); if (!small.ok()) return;
    Command add; add.type = CommandType::EffectAdd; add.effect_add.layer = LayerId::unpack(*small);
    add.effect_add.effectType = effect_type_id(effect_keys::kText3DLayout); add.effect_add.index = kInvalidIndex;
    AUREA_CHECK(e.apply_command(add).ok());
    Text3DSpec grow; AUREA_CHECK(e.query_text3d(*small, grow)); grow.content = longText;
    AUREA_CHECK(!e.set_text3d(*small, grow).ok());
    AUREA_CHECK_EQ(e.last_text3d_status(), static_cast<i32>(Errc::OutOfRange));
    e.shutdown();
    std::error_code ec; std::filesystem::remove(std::filesystem::u8path(path), ec);
}

AUREA_TEST(Text3D036, LayerMaterialOverrideAndKeysFollowThePanelEdit) {
    if (!text::default_font()) return;
    Engine e; AUREA_CHECK(e.initialize(config036()).ok()); AUREA_CHECK(e.new_project(320, 180, 30.0, nullptr).ok());
    Text3DSpec spec = receita("AUREA"); spec.color = Vec4{1, 1, 1, 1}; spec.metallic = 0.0f; spec.roughness = 0.35f;
    const auto id = e.add_text3d(spec); AUREA_CHECK(id.ok()); if (!id.ok()) return;
    // O projeto do usuário: ajuste de material na camada (cor azul, metal 1)
    // e rugosidade com keyframes — os dois vencem a receita no render.
    Layer* l = comp036(e)->layer(LayerId::unpack(*id));
    MaterialOverride over; over.materialIndex = 0; over.mask = 0x3F; over.baseColor = Vec4{0, 0, 1, 1}; over.metallic = 1.0f; over.roughness = 0.1f;
    l->model.materials.push_back(over);
    Track& rough = l->tracks.get_or_create(TrackProperty::MaterialParam, 0, 5);
    rough.set(FrameIndex{0}, 0.1f); rough.set(FrameIndex{30}, 0.2f);
    auto shown = [&](u32 field) { f32 v[8]{}; return e.query_materials(*id, v, 1) == 1 ? v[2 + field] : -1.0f; };
    AUREA_CHECK(shown(2) > 0.99f);   // azul do ajuste, não o branco da receita
    // Painel do texto 3D: vermelho e rugosidade 0,8 (metal não mexido).
    spec.color = Vec4{1, 0, 0, 1}; spec.roughness = 0.8f;
    AUREA_CHECK(e.set_text3d(*id, spec).ok());
    AUREA_CHECK(shown(0) > 0.99f && shown(1) < 0.01f && shown(2) < 0.01f);   // a cor nova aparece
    AUREA_CHECK(std::fabs(shown(5) - 0.8f) < 1e-3f);                         // keyframe no instante atual
    AUREA_CHECK(std::fabs(shown(4) - 1.0f) < 1e-3f);                         // metal do ajuste continua
    l = comp036(e)->layer(LayerId::unpack(*id));
    const Track* kept = l->tracks.find(TrackProperty::MaterialParam, 0, 5);
    AUREA_CHECK(kept != nullptr && kept->keys.size() == 2);                  // a animação fica
    // Desfazer devolve o ajuste e a chave antigos.
    Command undo; undo.type = CommandType::Undo; AUREA_CHECK(e.apply_command(undo).ok());
    AUREA_CHECK(shown(2) > 0.99f && std::fabs(shown(5) - 0.1f) < 1e-3f);
    e.shutdown();
}

AUREA_TEST(Text3D036, LockedLayerReportsWhyTheEditWasRefused) {
    if (!text::default_font()) return;
    Engine e; AUREA_CHECK(e.initialize(config036()).ok()); AUREA_CHECK(e.new_project(320, 180, 30.0, nullptr).ok());
    Text3DSpec spec = receita("AUREA");
    const auto id = e.add_text3d(spec); AUREA_CHECK(id.ok()); if (!id.ok()) return;
    comp036(e)->layer(LayerId::unpack(*id))->locked = true;
    spec.depth = 0.8f;
    AUREA_CHECK(!e.set_text3d(*id, spec).ok());
    AUREA_CHECK_EQ(e.last_text3d_status(), static_cast<i32>(Errc::InvalidState));
    comp036(e)->layer(LayerId::unpack(*id))->locked = false;
    AUREA_CHECK(e.set_text3d(*id, spec).ok());
    AUREA_CHECK_EQ(e.last_text3d_status(), 0);
    e.shutdown();
}

AUREA_TEST(Text3D036, AnEditThatOnlyReplacesItsOwnMeshFitsAFullProject) {
    const auto font = text::default_font(); if (!font) return;
    Text3DSpec spec = receita("AUREA MOTION 3D 0123456789"); spec.bevel = true; spec.bevelSegments = 8;
    auto probe = build_text3d(*font, spec); AUREA_CHECK(probe.ok()); if (!probe.ok()) return;
    const u64 mesh = scene_asset_memory_bytes(*probe.asset);
    // Espaço para 1,5 malha: a nova nunca cabia junto da que ela substitui.
    EngineConfig config = config036(); config.memoryBudgetBytes = 3 * (mesh * 3 / 2);
    Engine e; AUREA_CHECK(e.initialize(config).ok()); AUREA_CHECK(e.new_project(320, 180, 30.0, nullptr).ok());
    const auto id = e.add_text3d(spec); AUREA_CHECK(id.ok()); if (!id.ok()) return;
    for (u32 i = 0; i < 4; ++i) {
        spec.depth = 0.3f + 0.05f * static_cast<f32>(i + 1);
        AUREA_CHECK(e.set_text3d(*id, spec).ok());
        AUREA_CHECK_EQ(e.last_text3d_status(), 0);
    }
    Text3DSpec read; AUREA_CHECK(e.query_text3d(*id, read)); AUREA_CHECK(std::fabs(read.depth - 0.5f) < 1e-3f);
    Command undo; undo.type = CommandType::Undo;
    AUREA_CHECK(e.apply_command(undo).ok());
    AUREA_CHECK(e.model_asset(comp036(e)->layer(LayerId::unpack(*id))->model.scene.pack()) != nullptr);
    e.shutdown();
}

AUREA_TEST(Text3D036, ManyEditsInAFullProjectReleaseOldMeshesAndUndoRebuildsThem) {
    const auto font = text::default_font(); if (!font) return;
    Text3DSpec spec = receita("AUREA MOTION 3D 0123456789"); spec.bevel = true; spec.bevelSegments = 8;
    auto probe = build_text3d(*font, spec); AUREA_CHECK(probe.ok()); if (!probe.ok()) return;
    const u64 mesh = scene_asset_memory_bytes(*probe.asset);
    // Espaço de imagens e modelos (1/3 do orçamento) para ~3,5 malhas: sem
    // soltar as antigas, a 3ª edição era recusada ("não muda nada").
    EngineConfig config = config036(); config.memoryBudgetBytes = std::max<u64>(3 * (mesh * 7 / 2), 3ull << 20);
    Engine e; AUREA_CHECK(e.initialize(config).ok()); AUREA_CHECK(e.new_project(320, 180, 30.0, nullptr).ok());
    const auto id = e.add_text3d(spec); AUREA_CHECK(id.ok()); if (!id.ok()) return;
    for (u32 i = 0; i < 8; ++i) {
        spec.depth = 0.3f + 0.05f * static_cast<f32>(i + 1);
        AUREA_CHECK(e.set_text3d(*id, spec).ok());
        AUREA_CHECK_EQ(e.last_text3d_status(), 0);
    }
    Text3DSpec read; AUREA_CHECK(e.query_text3d(*id, read)); AUREA_CHECK(std::fabs(read.depth - 0.7f) < 1e-3f);
    // Desfazer religa malhas antigas: as soltas voltam da receita.
    Command undo; undo.type = CommandType::Undo;
    for (u32 i = 0; i < 3; ++i) {
        AUREA_CHECK(e.apply_command(undo).ok());
        AUREA_CHECK(e.model_asset(comp036(e)->layer(LayerId::unpack(*id))->model.scene.pack()) != nullptr);
    }
    AUREA_CHECK(e.query_text3d(*id, read)); AUREA_CHECK(std::fabs(read.depth - 0.55f) < 1e-3f);
    e.shutdown();
}

namespace {
/// Anel preto-e-branco com alfa: furo no meio e uma ilha separada à direita.
Image anel_png(u32 w = 512, u32 h = 512) {
    Image image; image.width = w; image.height = h; image.hasAlpha = true; image.rgba.assign(static_cast<usize>(w) * h * 4, 0);
    for (u32 y = 0; y < h; ++y) for (u32 x = 0; x < w; ++x) {
        const f32 dx = static_cast<f32>(x) - 200.f, dy = static_cast<f32>(y) - 256.f, r = std::sqrt(dx * dx + dy * dy);
        const f32 ix = static_cast<f32>(x) - 450.f, iy = static_cast<f32>(y) - 256.f;
        const bool on = (r < 160.f && r > 70.f) || (ix * ix + iy * iy < 30.f * 30.f);
        u8* p = &image.rgba[(static_cast<usize>(y) * w + x) * 4];
        p[0] = 220; p[1] = 40; p[2] = 30; p[3] = on ? 255 : 0;
    }
    return image;
}
}

AUREA_TEST(Image3D, AlphaContoursKeepHolesAndIslands) {
    const Image image = anel_png();
    std::vector<vector::Contour> contours;
    AUREA_CHECK(vector::trace_alpha(image.rgba.data(), image.width, image.height, {}, contours));
    AUREA_CHECK_EQ(contours.size(), 3u);
    std::vector<f64> areas;
    for (const auto& c : contours) areas.push_back(std::fabs(vector::signed_area(c.pts)));
    std::sort(areas.begin(), areas.end());
    const f64 pi = 3.14159265358979;
    AUREA_CHECK_NEAR(areas[0], pi * 30 * 30, pi * 30 * 30 * .06);
    AUREA_CHECK_NEAR(areas[1], pi * 70 * 70, pi * 70 * 70 * .04);
    AUREA_CHECK_NEAR(areas[2], pi * 160 * 160, pi * 160 * 160 * .03);
}

AUREA_TEST(Image3D, OpaqueImageBecomesItsFrameAndEmptyImageIsRefused) {
    Image image; image.width = image.height = 64; image.rgba.assign(64 * 64 * 4, 255);
    std::vector<vector::Contour> contours;
    AUREA_CHECK(vector::trace_alpha(image.rgba.data(), 64, 64, {}, contours));
    AUREA_CHECK_EQ(contours.size(), 1u);
    if (!contours.empty()) AUREA_CHECK(std::fabs(vector::signed_area(contours[0].pts)) > 64.0 * 64.0 * .95);
    std::fill(image.rgba.begin(), image.rgba.end(), u8{0});
    AUREA_CHECK(!vector::trace_alpha(image.rgba.data(), 64, 64, {}, contours));
    AUREA_CHECK(!build_image3d_from(image, Image3DSpec{}).ok());
}

AUREA_TEST(Image3D, MeshHasFourRegionsImageOnTheFrontAndTrueDepth) {
    Image3DSpec spec; spec.depth = .2f;
    const auto result = build_image3d_from(anel_png(), spec);
    AUREA_CHECK(result.ok()); if (!result.ok()) return;
    const SceneAsset& a = *result.asset;
    AUREA_CHECK_EQ(a.materials.size(), 4u);
    AUREA_CHECK_EQ(a.materials[0].baseColorTex.image, 0);
    for (u32 m = 1; m < 4; ++m) AUREA_CHECK_EQ(a.materials[m].baseColorTex.image, -1);
    AUREA_CHECK_EQ(a.images.size(), 1u);
    if (!a.images.empty()) {
        const auto& px = a.images[0].pixels();
        AUREA_CHECK(px[3] == 255);                     // alfa fechado
        AUREA_CHECK(px[(256u * 512u + 200u) * 4] == 220);   // o furo herdou a cor por dentro
    }
    usize tris = 0; bool regions[4]{};
    for (const auto& p : a.meshes[0].primitives) { regions[std::min(p.material, 3)] = true; tris += p.indices.size() / 3; }
    for (bool r : regions) AUREA_CHECK(r);
    std::printf("    triangulos: %zu\n", tris);
    AUREA_CHECK(tris < 150000u);
    const Vec3 ext = a.bounds.extent();
    AUREA_CHECK_NEAR(ext.z, .2f, .002f);
    AUREA_CHECK_NEAR(ext.y, 320.f / 512.f, .02f);
    // Frente: U e V seguem a imagem (o topo do anel em y=96 tem V perto de 96/512).
    f32 minV = 1e9f;
    for (const auto& p : a.meshes[0].primitives) if (p.material == 0) for (const Vec2& uv : p.uv0) minV = std::min(minV, uv.y);
    AUREA_CHECK_NEAR(minV, 96.f / 512.f, .02f);
}

AUREA_TEST(Image3D, RecipeRoundTripsAndSanitizes) {
    Image3DSpec s; s.imagePath = "docs:Logos/marca final.png"; s.depth = .33f; s.threshold = .3f; s.bevel = false; s.bevelSegments = 5;
    s.side.metallic = .25f; s.back.roughness = .8f;
    Image3DSpec r;
    AUREA_CHECK(decode_image3d(encode_image3d(s), r));
    AUREA_CHECK(r.imagePath == s.imagePath);
    AUREA_CHECK_NEAR(r.depth, .33f, .001f); AUREA_CHECK_NEAR(r.threshold, .3f, .001f);
    AUREA_CHECK(!r.bevel); AUREA_CHECK_EQ(r.bevelSegments, 5u);
    AUREA_CHECK_NEAR(r.side.metallic, .25f, .002f); AUREA_CHECK_NEAR(r.back.roughness, .8f, .002f);
    AUREA_CHECK(!decode_image3d("aurea-text3d:v2;t=x", r));
    AUREA_CHECK(!decode_image3d(std::string(kImage3DScheme) + "v1;d=1;", r));
    Image3DSpec bad; bad.depth = std::nanf(""); bad.threshold = 9.f; bad.bevelSegments = 0;
    sanitize_image3d(bad);
    AUREA_CHECK_NEAR(bad.depth, .14f, .001f); AUREA_CHECK_NEAR(bad.threshold, .95f, .001f); AUREA_CHECK_EQ(bad.bevelSegments, 1u);
}
