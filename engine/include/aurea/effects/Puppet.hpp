#pragma once
// =============================================================================
//  Aurea / effects / Puppet.hpp
//
//  Fantoche (Puppet Pin do AE): pinos sobre a camada; arrastar um pino
//  deforma a malha triangulada da camada "o mais rígido possível" (ARAP de
//  Igarashi, Moscovich e Hughes 2005 — dois passos lineares: similaridade,
//  depois ajuste de escala). Tudo em px da camada.
//
//  Os pinos moram nos parâmetros (ocultos) do efeito `aurea.distort.puppet`:
//  por pino, liga/desliga, a posição de REPOUSO (onde foi posto na imagem
//  sem deformar) e a posição ATUAL (animável: keyframes no playhead).
// =============================================================================
#include "aurea/core/Types.hpp"
#include "aurea/core/Math.hpp"
#include "aurea/effects/Parameter.hpp"

#include <vector>

namespace aurea {
struct Layer;
}

namespace aurea::puppet {

inline constexpr const char* kPuppetKey = "aurea.distort.puppet";
/// 16 pinos no bloco original (ordem gravada desde a 0.0.3) e mais 16 num
/// segundo bloco no fim (1.1.6). Projeto antigo abre com os 16 de sempre.
inline constexpr u32 kBasePins = 16;
inline constexpr u32 kMaxPins = 32;

/// Índices dos parâmetros do efeito. Os pinos começam em `kFirstPin`, três
/// parâmetros por pino (ordem gravada no projeto: só cresce no fim).
enum Param : u32 {
    kTriangles = 0,   ///< densidade da malha (alvo de triângulos)
    kExpansion = 1,   ///< margem da malha além da camada (px)
    kRigidity = 2,    ///< 0..100: 100 = a camada inteira só gira/anda
    kFirstPin = 3,
};
/// CONTORNO da camada (a malha segue o que é opaco): grade kOutline×kOutline
/// sobre a caixa da camada, uma linha por parâmetro (24 bits num float —
/// inteiro exato). Gravado quando o primeiro pino entra (alfa da imagem ou o
/// recorte do Rotobrush). Tudo zero = sem contorno (a caixa inteira).
inline constexpr u32 kOutline = 24;
inline constexpr u32 kOutlineFirst = kFirstPin + kBasePins * 3;
/// Fim da disposição de antes do rig (1.1.5 e anteriores).
inline constexpr u32 kLegacyParamCount = kOutlineFirst + kOutline;
/// Segundo bloco de pinos (16..31), mesma ordem por pino.
inline constexpr u32 kPinBank2 = kLegacyParamCount;
[[nodiscard]] constexpr u32 pin_base(u32 i) noexcept {
    return i < kBasePins ? kFirstPin + i * 3 : kPinBank2 + (i - kBasePins) * 3;
}
[[nodiscard]] constexpr u32 pin_on(u32 i) noexcept { return pin_base(i); }
[[nodiscard]] constexpr u32 pin_rest(u32 i) noexcept { return pin_base(i) + 1; }
[[nodiscard]] constexpr u32 pin_pos(u32 i) noexcept { return pin_base(i) + 2; }

// --- Rig (1.1.6): tipo de cada pino, cadeias de balanço e parâmetros ---------
/// Tipo do pino. Posição = o de sempre (prende e arrasta). Goma = deixa a
/// região em volta mais dura (não prende). Dobra = gira a região em volta pelo
/// ângulo (a posição segue a malha). Sobreposição = a região em volta é
/// desenhada na frente (profundidade > 0) ou atrás (< 0) das outras.
enum PinType : u32 { kPinPosition = 0, kPinStarch, kPinBend, kPinOverlap, kPinTypeCount };
inline constexpr u32 kPinExtraFirst = kPinBank2 + kBasePins * 3;
[[nodiscard]] constexpr u32 pin_type(u32 i) noexcept { return kPinExtraFirst + i * 3; }
/// Ângulo do pino de dobra (graus, animável).
[[nodiscard]] constexpr u32 pin_angle(u32 i) noexcept { return kPinExtraFirst + i * 3 + 1; }
/// (quantidade, raio): goma 0..100; sobreposição −100..100 (frente +); raio
/// em fração da diagonal da camada.
[[nodiscard]] constexpr u32 pin_shape(u32 i) noexcept { return kPinExtraFirst + i * 3 + 2; }
inline constexpr f32 kDefaultPinRadius = 0.15f;

/// BALANÇO: cadeias de pinos da raiz à ponta, simuladas como molas amortecidas
/// em série (Verlet com passos fixos, determinístico a partir do início da
/// camada). A física segue o movimento da camada/pai e dos pinos animados.
inline constexpr u32 kMaxChains = 6;
inline constexpr u32 kMaxChainPins = 8;
enum ChainField : u32 {
    kChainOn = 0, kChainCount, kChainPinsA, kChainPinsB,
    kChainStiffness, kChainDamping, kChainGravity, kChainWind, kChainSpeed, kChainStrength,
    kChainWave, kChainTipWeight, kChainRandomness, kChainSeed, kChainAuto, kChainLockRoot, kChainPreset,
    kChainFields,
};
inline constexpr u32 kChainFirst = kPinExtraFirst + kMaxPins * 3;
[[nodiscard]] constexpr u32 chain_param(u32 chain, u32 field) noexcept { return kChainFirst + chain * kChainFields + field; }
enum SwayPreset : u32 { kPresetCustom = 0, kPresetLight, kPresetMedium, kPresetHeavy, kPresetCount };

/// PARÂMETROS do rig (Live2D): um valor animável por parâmetro (−1..1) e a
/// faixa mostrada (0 = 0..1, 1 = −1..1). Nome e poses: EffectInstance::puppetRig.
inline constexpr u32 kMaxRigParams = 8;
inline constexpr u32 kRigFirst = kChainFirst + kMaxChains * kChainFields;
[[nodiscard]] constexpr u32 rig_value(u32 p) noexcept { return kRigFirst + p * 2; }
[[nodiscard]] constexpr u32 rig_range(u32 p) noexcept { return kRigFirst + p * 2 + 1; }
inline constexpr u32 kParamCount = kRigFirst + kMaxRigParams * 2;
static_assert(kParamCount <= 1024, "o leitor do projeto recusa efeitos com mais de 1024 parâmetros");

struct Pin {
    Vec2 rest{};
    Vec2 pos{};
    u32 type = kPinPosition;
    f32 angle = 0.0f;    ///< radianos (dobra)
    f32 amount = 0.0f;   ///< goma 0..1; sobreposição −1..1
    f32 radius = 0.0f;   ///< px
};

/// Física de uma cadeia (as réguas do painel, nas unidades delas).
struct SwayParams {
    f32 stiffness = 55.0f;   ///< 0..100
    f32 damping = 30.0f;     ///< 0..100
    f32 gravity = 30.0f;     ///< −100..100
    f32 wind = 0.0f;         ///< 0..100
    f32 speed = 100.0f;      ///< 10..400 %
    f32 strength = 100.0f;   ///< 0..200 %
    f32 wave = 10.0f;        ///< 0..100
    f32 tipWeight = 40.0f;   ///< 0..100
    f32 randomness = 20.0f;  ///< 0..100
    u32 seed = 1;
    bool autoSway = true;
    bool lockRoot = true;
};
[[nodiscard]] SwayParams sway_preset(u32 preset) noexcept;
/// Faixa de cada campo da cadeia (mín, máx); falso para campos sem régua.
bool chain_field_range(u32 field, f32& lo, f32& hi) noexcept;

struct SwayChain {
    u32 count = 0;
    u32 pins[kMaxChainPins]{};
    SwayParams p;
};

/// Pinos da cadeia em dois floats (4 índices de 5 bits cada: inteiro exato).
[[nodiscard]] f32 pack_chain_pins(const u32* pins, u32 count, u32 half) noexcept;
void unpack_chain_pins(f32 a, f32 b, u32 count, u32* pins) noexcept;

/// Um quadro de entrada da simulação: mundo ← camada (afim 2D: a b c d tx ty,
/// x' = a·x + c·y + tx, y' = b·x + d·y + ty) e o alvo de cada pino (px).
struct SwayFrame {
    f32 m[6] = {1, 0, 0, 1, 0, 0};
    Vec2 pins[kMaxPins]{};
};
/// Amostra o quadro LOCAL `frame` (inteiro) da camada.
using SwaySampler = void (*)(void* user, i64 frame, SwayFrame& out);

/// Deslocamento (px da camada) de cada pino no instante local `t` (quadros,
/// fracionário). Simula do quadro `first` (o início da camada) em passos fixos
/// (`fps`·n por segundo) e guarda o estado de cada quadro num cache global
/// indexado por `inputHash` (tudo o que muda a simulação); a volta ao mesmo
/// instante, em qualquer ordem, dá o mesmo resultado. Fora das cadeias = 0.
void sway_offsets(const std::vector<SwayChain>& chains, SwaySampler sample, void* user, i64 first, f64 t,
                  f64 fps, u64 inputHash, Vec2 out[kMaxPins]);
/// Esvazia o cache da simulação (testes).
void sway_cache_clear() noexcept;
/// Quantos quadros a última chamada simulou (testes: o cache foi usado?).
[[nodiscard]] u64 sway_steps_simulated() noexcept;

/// Deslocamento dos pinos pelos parâmetros do rig: valores `values[p]` em
/// −1..1, poses de `rig` (fração) → `delta`/`angle` por pino (fração, graus).
void rig_offsets(const std::vector<PuppetRigParam>& rig, const f32* values, u32 count, Vec2 delta[kMaxPins],
                 f32 angle[kMaxPins]) noexcept;

/// O rig inteiro de uma camada no instante: render (PuppetEffect) e palco
/// (EnginePuppet) passam por aqui — o palco mostra o que exporta.
struct RigInput {
    const Layer* layer = nullptr;            ///< dona das trilhas do efeito (tempo local)
    const EffectInstance* effect = nullptr;
    f32 width = 1.0f, height = 1.0f;         ///< caixa da camada (px)
    f64 fps = 30.0;
    f64 compOffset = 0.0;                    ///< instante da composição = local + compOffset
    /// Mundo ← camada (afim 2D, como SwayFrame::m) no instante da composição,
    /// com os pais. Nulo/falso = identidade (o balanço não herda movimento).
    bool (*world)(void* user, f64 compTime, f32 m[6]) = nullptr;
    void* user = nullptr;
};
/// Valor de um componente do parâmetro no instante local (keys ou constante).
[[nodiscard]] f32 param_at(const Layer& l, const EffectInstance& e, u32 param, u32 component, f64 local) noexcept;
[[nodiscard]] bool pin_enabled(const EffectInstance& e, u32 i) noexcept;
/// Valores −1..1 dos parâmetros do rig (0 nos vazios).
void rig_values_at(const Layer& l, const EffectInstance& e, f64 local, f32 out[kMaxRigParams]) noexcept;
/// Cadeias ligadas e válidas (≥ 2 pinos ligados), na ordem das vagas;
/// `slots` (opcional) = a vaga de cada uma.
void chains_of(const EffectInstance& e, std::vector<SwayChain>& out, std::vector<u32>* slots = nullptr);
/// Tudo o que muda a simulação do balanço desta camada (trilhas, constantes,
/// poses, tempo, tamanho) num número.
[[nodiscard]] u64 rig_input_hash(const Layer& l, const EffectInstance& e, f32 w, f32 h, f64 fps) noexcept;
/// Pinos ligados (px) no instante local: animados + parâmetros do rig e, com
/// `sway`, o balanço das cadeias. `index` = o pino de cada um.
void rig_pins(const RigInput& in, f64 local, bool sway, std::vector<Pin>& out, std::vector<u32>* index = nullptr);

/// Malha triangulada em px da camada (repouso).
struct Mesh {
    std::vector<Vec2> rest;
    std::vector<u32> tris;   ///< 3 índices por triângulo
};

/// Grade triangulada sobre (−exp, −exp)–(w+exp, h+exp) com ~`triangles`
/// triângulos. `occupancy` (opcional, `ow`×`oh` células 0/1 sobre a camada)
/// tira os triângulos sem nada opaco por perto — a malha segue o contorno.
void build_mesh(f32 width, f32 height, u32 triangles, f32 expansion, Mesh& out,
                const u8* occupancy = nullptr, u32 ow = 0, u32 oh = 0);

/// Vértices deformados (mesma ordem de `mesh.rest`). Sem pino: cópia do
/// repouso. `rigidity` 0..1 mistura o ARAP com o melhor movimento rígido.
/// Cada parte solta da malha (contorno em pedaços) segue só os pinos dela:
/// sem pino fica em repouso, com um pino só translada.
/// Goma: triângulos perto ficam mais duros. Dobra: a região gira pelo ângulo
/// (com um pino de posição ou nenhum na parte, a dobra também a move).
/// Sobreposição só muda a ordem de desenho (`draw_order`).
void deform(const Mesh& mesh, const std::vector<Pin>& pins, f32 rigidity, std::vector<Vec2>& out);

/// Ordem de desenho dos triângulos (de trás para a frente) pelos pinos de
/// sobreposição. Vazio = sem sobreposição (a ordem da malha).
void draw_order(const Mesh& mesh, const std::vector<Pin>& pins, std::vector<u32>& order);

/// Linhas do contorno (kOutline floats) → células 0/1 (kOutline²). false = vazio.
bool outline_cells(const f32* rows, std::vector<u8>& cells);
/// Cobertura (0..1, `w`×`h`, linha a linha) → linhas do contorno. `threshold`
/// = cobertura mínima de algum pixel da célula para ela contar.
void outline_rows(const f32* coverage, u32 w, u32 h, f32 threshold, f32* rows);

/// Ponto da imagem em repouso sob `p` (px da camada) na malha deformada
/// `deformed`; false = fora da malha (devolve o próprio ponto).
bool rest_point(const Mesh& mesh, const std::vector<Vec2>& deformed, Vec2 p, Vec2& rest) noexcept;

} // namespace aurea::puppet
