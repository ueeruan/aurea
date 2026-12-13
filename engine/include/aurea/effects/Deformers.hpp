#pragma once
// =============================================================================
//  Aurea / effects / Deformers.hpp
//
//  1.2.0 (F9) — DEFORMADORES estilo Live2D (`aurea.rig.deformers`).
//
//  1. Warp: grade de (cols+1)×(rows+1) pontos (3..10 divisões) sobre uma caixa
//     da camada. Os pontos viram retalhos de Coons com alças Catmull-Rom (a
//     mesma conta da Malha de deformação, MeshWarp.hpp): a grade parada é a
//     identidade exata; arrastar um ponto dobra tudo o que está dentro. Fora
//     da caixa o desvio some em uma célula (sem rasgo na borda).
//  2. Hierarquia: o pai deforma o resultado do filho. Para um ponto p da
//     camada: F(p) = W_raiz(... W_pai(W_filho(p))). Irmãos somam os desvios
//     (não se encadeiam), então cada grade mostrada no palco é a do próprio
//     deformador levada só pelos ancestrais.
//  3. Keyforms: formas da grade gravadas em valores do parâmetro ligado (A, e
//     B na grade 2D). Entre duas keyforms vizinhas a forma é interpolada
//     linearmente (2D: ao longo de A em cada linha de B, depois ao longo de
//     B). Um parâmetro pode dirigir quantos deformadores quiser.
//  4. Pêndulo: entrada → saída com período, força e amortecimento. A física é
//     simulada do início da camada em passos fixos e guardada num cache por
//     hash da entrada: prévia, scrub em qualquer ordem e exportação dão o
//     mesmo valor.
//
//  O valor de cada parâmetro (o único keyframe do rig) mora nos parâmetros
//  OCULTOS do efeito (`value_param`); nomes, faixas, deformadores e pêndulos
//  em EffectInstance::deformerRig (seção Deformers do projeto).
// =============================================================================
#include "aurea/core/Math.hpp"
#include "aurea/core/Types.hpp"
#include "aurea/effects/Parameter.hpp"

#include <vector>

namespace aurea {
struct Layer;
}

namespace aurea::deformer {

inline constexpr const char* kDeformersKey = "aurea.rig.deformers";
inline constexpr u32 kMinDivisions = 3;
inline constexpr u32 kMaxDivisions = 10;
inline constexpr u32 kDefaultDivisions = 5;
inline constexpr u32 kMaxDeformers = 24;
inline constexpr u32 kMaxParams = 8;
inline constexpr u32 kMaxPendulums = 6;
inline constexpr u32 kMaxKeyforms = 64;
/// Pontos por eixo da grade tesselada que vai para a GPU (prévia = export).
inline constexpr u32 kRenderGrid = 97;
/// Quadros simulados no máximo (30 min a 30 qps); além disso, sem física.
inline constexpr u32 kMaxSimFrames = 54000;

/// Parâmetros ocultos do efeito: o valor (animável) de cada vaga.
[[nodiscard]] constexpr u32 value_param(u32 p) noexcept { return p; }
inline constexpr u32 kParamCount = kMaxParams;

[[nodiscard]] constexpr u32 point_count(const DeformerNode& d) noexcept { return (d.cols + 1) * (d.rows + 1); }
/// Ponto de repouso `i` (fração da camada).
[[nodiscard]] Vec2 rest_point(const DeformerNode& d, u32 i) noexcept;
/// Ajusta divisões (3..10) e a caixa (finita, ordenada, mínimo 1 %).
void sanitize(DeformerNode& d) noexcept;
/// O pai `parent` serve para `d` (existe, não é ele mesmo nem um descendente)?
[[nodiscard]] bool valid_parent(const DeformerRig& rig, u32 d, i32 parent) noexcept;
/// Profundidade na árvore (raiz = 0; ciclo = 0).
[[nodiscard]] u32 depth(const DeformerRig& rig, u32 d) noexcept;
/// O parâmetro `p` existe (vaga com nome)?
[[nodiscard]] bool param_used(const DeformerRig& rig, i32 p) noexcept;

/// Desvios interpolados das keyforms nos valores `values` (por vaga). Sem
/// parâmetro ligado (ou sem keyform) = a forma `base`.
void shape_at(const DeformerRig& rig, const DeformerNode& d, const f32* values, std::vector<Vec2>& offsets);
/// Índice da keyform exatamente nos valores atuais (tolerância 1e-4), ou −1.
[[nodiscard]] i32 keyform_at(const DeformerRig& rig, const DeformerNode& d, const f32* values) noexcept;
/// Reamostra desvios de uma grade para outra (bilinear).
void resample(const std::vector<Vec2>& from, u32 fc, u32 fr, u32 tc, u32 tr, std::vector<Vec2>& to);

/// O rig resolvido num instante: por deformador, os pontos deformados (no
/// espaço do pai) e os valores da Malha de deformação (retalhos de Coons).
struct Solved {
    std::vector<std::vector<Vec2>> points;
    std::vector<std::vector<f32>> warp;
    std::vector<u8> moved;              ///< 1 = a forma sai do repouso
    std::vector<std::vector<u32>> children;
    std::vector<u32> roots;
    bool identity = true;               ///< nenhum deformador sai do repouso
};
void solve(const DeformerRig& rig, const f32* values, Solved& out);
/// W_d(p): só o deformador `d` (com o desvio que some fora da caixa).
[[nodiscard]] Vec2 warp_one(const DeformerRig& rig, const Solved& s, u32 d, Vec2 p) noexcept;
/// F(p): o ponto da camada depois de toda a árvore.
[[nodiscard]] Vec2 map_point(const DeformerRig& rig, const Solved& s, Vec2 p) noexcept;
/// Leva `p` (espaço do deformador `d`) pelos ANCESTRAIS de `d` (não por ele).
[[nodiscard]] Vec2 map_ancestors(const DeformerRig& rig, const Solved& s, u32 d, Vec2 p) noexcept;
/// Inverso de `map_ancestors` (Newton): o ponto no espaço de `d` que aparece em `target`.
[[nodiscard]] Vec2 unmap_ancestors(const DeformerRig& rig, const Solved& s, u32 d, Vec2 target) noexcept;
/// Grade g×g da camada deformada (fração), linha a linha, para a GPU.
void tessellate(const DeformerRig& rig, const Solved& s, u32 g, std::vector<Vec2>& out);

// --- Parâmetros e pêndulo ------------------------------------------------------

/// Valor guardado (constante ou keyframes) da vaga `p` no instante local,
/// limitado à faixa do parâmetro.
[[nodiscard]] f32 keyed_value(const Layer& l, const EffectInstance& e, u32 p, f64 local) noexcept;
/// Amostra os valores guardados de todas as vagas no instante local (fracionário).
using InputSampler = void (*)(void* user, f64 local, f32 values[kMaxParams]);
/// Valores com a física: entra `keyed` (os guardados em `t`), sai com as saídas
/// dos pêndulos somadas. Simula de `first` (início da camada) em passos fixos
/// (`fps`·n por segundo), cache global por `inputHash`.
void simulate(const DeformerRig& rig, InputSampler sample, void* user, i64 first, f64 t, f64 fps, u64 inputHash,
              f32 values[kMaxParams]);
/// Tudo o que muda a simulação (trilhas e constantes do efeito, rig, tempo).
[[nodiscard]] u64 input_hash(const Layer& l, const EffectInstance& e, f64 fps) noexcept;
/// Valores efetivos no instante local: guardados + pêndulos. `keyed` (opcional)
/// recebe só os guardados.
void values_at(const Layer& l, const EffectInstance& e, f64 local, f64 fps, f32 out[kMaxParams],
               f32* keyed = nullptr);
void pendulum_cache_clear() noexcept;
[[nodiscard]] u64 pendulum_steps_simulated() noexcept;

} // namespace aurea::deformer
