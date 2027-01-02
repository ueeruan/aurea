#pragma once
// =============================================================================
//  Aurea / scene3d / ForceField3D.hpp — efeito "Campo de força" (aurea.3d.force_field)
//
//  Aplicado em UMA camada 3D, move as OUTRAS em volta: puxa, afasta e gira em
//  órbita, sem atravessar o dono nem umas às outras. O dono não se mexe.
//
//  Fórmula fechada do instante: nada é simulado quadro a quadro, então tocar,
//  pular e exportar dão a mesma posição. O atraso e a mola são a resposta ao
//  degrau de um oscilador amortecido, somada sobre a história da força e da
//  posição do dono numa grade presa ao começo da camada.
//
//  Um lugar só aplica o deslocamento: a cadeia de mundos (timeline/LayerWorld).
//  Por isso sombra, traçado de raios, desfoque, filhos e câmera já leem a
//  posição movida. Só vale com um `Scope` aberto na thread; fora dele (gizmo,
//  edição) a cadeia devolve a posição original da camada.
// =============================================================================
#include "aurea/core/Handle.hpp"
#include "aurea/core/Math.hpp"
#include "aurea/core/Types.hpp"

#include <memory>
#include <vector>

namespace aurea {
class Composition;
class ParameterRegistry;
struct Layer;
struct EffectInstance;
enum class DeviceTier : u8;
}

namespace aurea::scene3d {
struct SceneAsset;
namespace copies3d { struct Copy; }

namespace force_field3d {

inline constexpr char kKey[] = "aurea.3d.force_field";

/// Índices dos parâmetros (fixos nos projetos salvos: só acrescentar no fim).
enum : u32 {
    kMode = 0, kStrength, kRange, kSoftness, kGap, kOrbit, kOrbitAxis, kTilt, kSpin, kDelay, kBounce,
    kVariation, kEnter, kWho, kLayerA, kLayerB, kLayerC, kLayerD, kSeed, kParamCount
};
enum : u32 { kPull = 0, kPush };
enum : u32 { kEveryone = 0, kOnlyChosen, kAllButChosen };

void declare_parameters(ParameterRegistry& p);
[[nodiscard]] const ParameterRegistry& parameters();
[[nodiscard]] const EffectInstance* find(const Layer& layer) noexcept;
/// Alguma camada 3D visível da composição tem o efeito ligado?
[[nodiscard]] bool present(const Composition& comp) noexcept;

/// LOW 60, MID 120, HIGH 250, ULTRA 400 objetos com contato entre si; os
/// demais só respeitam o dono.
void set_device_tier(DeviceTier tier) noexcept;
[[nodiscard]] u32 body_cap_for(DeviceTier tier) noexcept;
[[nodiscard]] u32 body_cap() noexcept;

/// Liga o deslocamento na cadeia de mundos desta thread enquanto vive.
/// Aninhável: vale o de fora. `fn` = o modelo já carregado de uma camada.
/// `editing` (opcional) = a camada que o gizmo edita: ela fica na posição
/// original, que é a que o arrasto muda; as outras, inclusive o pai, movidas.
class Scope {
public:
    using Lookup = std::shared_ptr<const SceneAsset> (*)(void* ctx, AssetId id);
    Scope(Lookup fn, void* ctx, LayerId editing = {}) noexcept;
    ~Scope();
    Scope(const Scope&) = delete;
    Scope& operator=(const Scope&) = delete;
private:
    bool owned_ = false;
};

/// 0 = sem campo na composição (ou sem Scope); 1 = mundo deslocado; 2 = mundo
/// original, pedido pela própria conta do campo.
[[nodiscard]] u32 world_mode(const Composition& comp) noexcept;
/// Deslocamento rígido (mundo ← mundo) da camada no instante; nulo = nenhum.
/// `seen` = a câmera mira nela: vale a posição da tela mesmo em edição.
[[nodiscard]] const Mat4* delta(const Composition& comp, const Layer& layer, f64 time, bool seen = false) noexcept;
/// Cópias do repetidor: cada uma é um objeto do campo.
void move_copies(const Composition& comp, const Layer& layer, f64 time, std::vector<copies3d::Copy>& copies) noexcept;

// --- Peças da conta (testes) --------------------------------------------------
/// Resposta ao degrau da mola: 0 em `age` <= 0, 1 no fim. `delay` em segundos.
[[nodiscard]] f64 step_response(f64 age, f64 delay, f64 bounce) noexcept;
/// Influência de 1 (encostado) a 0 (no alcance). `softness` de 0 a 1.
[[nodiscard]] f32 falloff(f32 distance, f32 range, f32 softness) noexcept;

/// Caixa orientada com o quanto ela é redonda (1 = elipsoide, √3 = caixa).
struct Body {
    Vec3 center{};
    Vec3 axis[3]{{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
    Vec3 half{50, 50, 50};
    f32 round = 1.7320508f;
    f32 swept = 0.0f;   ///< 1 = está girando: ocupa a bola que o giro varre
    [[nodiscard]] f32 support(Vec3 n) const noexcept;
    [[nodiscard]] f32 radius() const noexcept;
};
/// Distância entre os centros, na direção `n`, em que os dois só se tocam.
[[nodiscard]] f32 contact_distance(const Body& a, const Body& b, Vec3 n) noexcept;

/// O que o campo fez no instante (testes e medição).
struct Report { u32 fields = 0, bodies = 0, obstacles = 0; std::vector<Body> owners, moved; std::vector<Vec3> rest; };
[[nodiscard]] Report report(const Composition& comp, f64 time);

} // namespace force_field3d
} // namespace aurea::scene3d
