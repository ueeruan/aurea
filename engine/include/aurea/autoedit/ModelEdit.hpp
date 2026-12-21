// =============================================================================
//  Aurea / autoedit / ModelEdit.hpp — "Model Edit by Aurea" / AureaEdita (20/12/2026)
//
//  O estilo da edit do Paquetá no avião, medido quadro a quadro contra o bruto
//  (build/paqueta-aviao): cada clipe é uma VOLTA de 4 batidas com rampa de
//  velocidade (rápido na batida, ~0,4× no resto), zoom que alterna a cada
//  batida, chicote horizontal com borrão e queda de exposição no corte, cor
//  que alterna entre as voltas (viva / apagada) e RGB no tempo na entrada a
//  partir da 3ª volta. O molde (ModelEditStyle.inl) é uma volta medida; aqui
//  ele é esticado para as batidas de quem edita.
//
//  Regras puras: sem projeto, sem arquivo. EngineModelEdit.cpp monta as camadas.
// =============================================================================
#pragma once

#include "aurea/core/Types.hpp"

#include <string>
#include <vector>

namespace aurea::autoedit::model {

inline constexpr const char* kModelAurea = "model_edit_aurea";
/// Andamento da edit original (batida de ~16,5 quadros a 30 qps).
inline constexpr f64 kDefaultBpm = 108.0;
inline constexpr u32 kBeatsPerBlock = 4;
/// Quadros do molde perto do corte que são da transição (chicote, borrão,
/// exposição): os primeiros só entram no começo do clipe; os últimos, no fim.
inline constexpr f32 kWhipInFrames = 8.0f;
inline constexpr f32 kWhipOutFrames = 6.0f;

/// Batidas (quadros da composição, crescentes) que cobrem [from, to]: as
/// marcadas por quem edita e, antes da primeira e depois da última, a grade
/// no período mediano delas. Com menos de duas marcas, a grade de `bpm`
/// começando em `from`.
[[nodiscard]] std::vector<f64> beat_grid(std::vector<f64> marks, f64 from, f64 to, f64 fps, f64 bpm = kDefaultBpm);

/// Um trecho da timeline que recebe uma volta do molde.
struct Block {
    u32 clip = 0;              ///< índice do clipe (ordem na timeline)
    f64 start = 0, end = 0;    ///< quadros da composição [start, end)
    std::vector<f64> beats;    ///< batidas dentro do trecho (a 1ª = start)
    bool whipIn = true;        ///< começa num corte (chicote de entrada)
    bool whipOut = true;       ///< termina num corte (chicote de saída)
    bool loopSource = false;   ///< volta a fonte para o ponto de entrada do clipe
    u32 index = 0;             ///< ordem da volta na edit (cor e RGB no tempo)
};

/// Modelo (aba Modelos): `blocks` voltas de 4 batidas a partir da 1ª batida,
/// os clipes em ciclo (um clipe só = o loop da edit original).
[[nodiscard]] std::vector<Block> arrange_blocks(u32 clipCount, const std::vector<f64>& beats, u32 blocks);

/// AureaEdita: os clipes como quem edita pôs. Cada corte vai para a batida
/// mais perto (até meia batida); um clipe longo vira várias voltas seguidas
/// (sem chicote entre elas e com a fonte seguindo).
struct Placed { f64 start = 0, end = 0; };
[[nodiscard]] std::vector<Block> placed_blocks(const std::vector<Placed>& clips, const std::vector<f64>& beats);

/// O molde num quadro da timeline.
struct Sample {
    f32 speed = 1;        ///< fonte avançada por quadro
    f32 zoom = 1;         ///< escala / escala que cobre a composição
    f32 offsetX = 0;      ///< deslocamento do centro (fração da largura da composição)
    f32 offsetY = 0;
    f32 rotation = 0;     ///< graus
    f32 blurH = 0;        ///< caixa do borrão horizontal (fração da largura)
    f32 blurV = 0;
    f32 exposure = 0;     ///< paradas
    f32 rgb = 0;          ///< intensidade do RGB no tempo (0..100)
};
[[nodiscard]] Sample sample(const Block& block, f64 frame);

/// Quadro da fonte em cada quadro do trecho, começando em `sourceIn` e preso
/// em [0, sourceLast]: se o molde pedir mais fonte do que o clipe tem, as
/// velocidades encolhem por igual.
[[nodiscard]] std::vector<f64> source_curve(const Block& block, f64 sourceIn, f64 sourceLast);

/// Os dois looks medidos (.cube 17³): viva nas voltas ímpares, apagada nas pares.
[[nodiscard]] std::string look_cube(bool vivid);
[[nodiscard]] inline bool vivid_look(u32 blockIndex) noexcept { return blockIndex % 2u == 0u; }

/// Mantém só as chaves que a interpolação linear não refaz (erro ≤ tol).
struct Key { i64 frame; f64 value; };
[[nodiscard]] std::vector<Key> simplify(const std::vector<Key>& keys, f64 tolerance);

} // namespace aurea::autoedit::model
