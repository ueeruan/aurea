#pragma once
// =============================================================================
//  Aurea / scene3d / Deform3D.hpp — efeito "Deformar 3D" (aurea.3d.deform)
//
//  Deformadores não destrutivos do objeto 3D (modelo importado, forma 3D,
//  texto 3D): torcer, dobrar, afunilar, esticar com volume, onda, ruído e
//  esfera. Cada efeito na camada é UM deformador; a ordem da pilha é a ordem
//  dos efeitos. Todos são funções só da POSIÇÃO do ponto (nunca da normal),
//  então vértices duplicados na mesma posição continuam juntos: a malha não
//  abre frestas nas quinas.
//
//  Como funciona (igual nas duas plataformas, prévia = export):
//    1. MALHA (uma vez por modelo, em cache): as arestas compridas são
//       divididas até o comprimento que a classe do aparelho permite — um cubo
//       de 12 triângulos não teria onde dobrar. Modelo acima do teto é
//       simplificado. O modelo original nunca muda.
//    2. DEFORMAÇÃO (CPU, no caminho dos morphs): posição, normal e tangente do
//       quadro vão no buffer que cor, sombra, vetores e sonda já leem. O
//       resultado fica em cache: deformação parada não é recalculada.
//  Tudo neutro (ou o efeito desligado) = o asset original, imagem igual.
//
//  Fórmulas: A. Barr, "Global and Local Deformations of Solid Primitives"
//  (SIGGRAPH 1984). Implementação própria.
// =============================================================================
#include "aurea/core/Math.hpp"
#include "aurea/core/Types.hpp"
#include "aurea/scene3d/SceneAsset.hpp"

#include <memory>
#include <vector>

namespace aurea {
class ParameterRegistry;
struct Layer;
enum class DeviceTier : u8;
}

namespace aurea::scene3d::deform3d {

inline constexpr char kKey[] = "aurea.3d.deform";

/// Índices dos parâmetros (fixos nos projetos salvos: só acrescentar no fim).
enum : u32 {
    kType = 0, kAxis, kAngle, kStrength, kDirection, kAnchor, kStart, kEnd,
    kSize, kPhase, kSpeed, kWaveShape, kSeed, kMix, kMeshDetail, kParamCount
};
enum class Kind : u32 { Twist = 0, Bend, Taper, Stretch, Wave, Noise, Sphere, Count };
enum : u32 { kAnchorCenter = 0, kAnchorStart, kAnchorEnd };

/// Deformadores ligados que valem numa camada (os seguintes são ignorados).
inline constexpr u32 kMaxOps = 8;

void declare_parameters(ParameterRegistry& p);
[[nodiscard]] const ParameterRegistry& parameters();

/// Um deformador já avaliado no instante. Sem ponteiro: entra inteiro nas
/// chaves de cache.
struct Op {
    u32 kind = 0, axis = 1, anchor = 0, shape = 0, seed = 0;
    f32 angle = 0.0f;       ///< rad (torcer, dobrar)
    f32 strength = 0.0f;    ///< 1 = 100%
    f32 direction = 0.0f;   ///< rad em volta do eixo
    f32 start = 0.0f, end = 1.0f;
    f32 size = 0.5f;        ///< comprimento da onda / grão, fração do objeto
    f32 phase = 0.0f;       ///< voltas (onda) ou deslocamento no tempo (ruído)
    f32 mix = 1.0f;
    [[nodiscard]] bool operator==(const Op&) const noexcept = default;
};

struct Stack {
    std::vector<Op> ops;    ///< só os que mudam alguma coisa
    [[nodiscard]] bool operator==(const Stack&) const noexcept = default;
};

/// Pilha da camada no instante (tempo local, em quadros). Nulo = nada muda.
[[nodiscard]] std::shared_ptr<const Stack> evaluate(const Layer& layer, f64 localFrames, f64 fps);
/// Há "Deformar 3D" ligado na camada?
[[nodiscard]] bool active(const Layer& layer) noexcept;
/// A pilha muda com o tempo (keyframe ou velocidade)? Desfoque de movimento.
[[nodiscard]] bool animated(const Layer& layer) noexcept;

/// Aplica a pilha a um ponto em coordenadas NORMALIZADAS (centro da caixa na
/// origem, maior lado = 1). `half` = meia caixa nessas unidades.
[[nodiscard]] Vec3 deform_point(const Stack& stack, Vec3 half, Vec3 q) noexcept;

/// Teto de vértices da malha preparada, pela classe do aparelho:
/// LOW 12 mil, MID 25 mil, HIGH 50 mil, ULTRA 90 mil.
void set_device_tier(DeviceTier tier) noexcept;
[[nodiscard]] u32 vertex_cap_for(DeviceTier tier) noexcept;
[[nodiscard]] u32 vertex_cap() noexcept;

/// Malha preparada para deformar (com cache). `detail` 0 = automática, 1 =
/// leve, 2 = fina. Mesmos nós, materiais, esqueleto e animações do original.
struct Refined {
    std::shared_ptr<const SceneAsset> asset;
    u64 key = 0;                ///< chave do modelo na GPU
    [[nodiscard]] bool valid() const noexcept { return asset != nullptr; }
};
[[nodiscard]] Refined refine(const std::shared_ptr<const SceneAsset>& source, u64 sourceKey, u32 detail);
/// Maior "Detalhe da malha" pedido na camada.
[[nodiscard]] u32 mesh_detail(const Layer& layer) noexcept;
void clear_cache() noexcept;

/// Saída de uma primitiva deformada. `space` = cena do modelo ← vértice (a
/// matriz do nó; identidade na malha com esqueleto, que é deformada em
/// repouso); `box` = a caixa de referência nesse espaço.
struct Streams {
    std::vector<Vec3> positions, normals;
    std::vector<Vec4> tangents;
    Aabb bounds{};
};
/// `basePositions`/`baseNormals` = a primitiva já com morph (nulo = a própria).
/// Falso = matriz sem inversa: quem chama desenha sem deformar.
bool deform_primitive(const Primitive& p, const Stack& stack, const Mat4& space, const Aabb& box,
                      const Vec3* basePositions, const Vec3* baseNormals, Streams& out);

/// O mesmo, com o cache dos últimos resultados (só primitiva sem morph).
[[nodiscard]] std::shared_ptr<const Streams> cached_streams(const std::shared_ptr<const SceneAsset>& asset,
                                                            const Primitive& p, const Stack& stack,
                                                            const Mat4& space, const Aabb& box);

/// Caixa de referência: a da cena em repouso ou, para malha com esqueleto, a
/// união das malhas com skin no espaço delas.
[[nodiscard]] Aabb reference_box(const SceneAsset& asset, bool skinned) noexcept;

} // namespace aurea::scene3d::deform3d
