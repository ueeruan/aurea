#pragma once
// =============================================================================
//  Aurea / scene3d / Physics3D.hpp — efeito "Queda com física" (aurea.3d.physics)
//
//  Corpos rígidos (caixas e esferas) que caem, batem, empilham e param. O
//  corpo é cada CÓPIA do repetidor / do espalhar, cada PARTE do objeto (letra
//  do texto 3D, parte da forma, malha do modelo) ou o objeto inteiro.
//
//  Determinístico: passo fixo de 1/60 s com 4 subpassos, sem relógio, sem
//  thread e sem sorteio fora da semente. A trajetória é gravada em cache à
//  medida que a reprodução pede; pular no tempo e exportar leem a mesma
//  gravação. Os parâmetros valem no INÍCIO da queda (sem keyframe).
//
//  Contatos: teste de eixos separadores + recorte de faces, impulsos
//  sequenciais com contato macio e reaproveitamento do impulso anterior
//  (E. Catto, GDC 2006 e "Solver2D", 2024). Implementação própria.
// =============================================================================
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

namespace physics3d {

inline constexpr char kKey[] = "aurea.3d.physics";

/// Índices dos parâmetros (fixos nos projetos salvos: só acrescentar no fim).
enum : u32 {
    kStart = 0, kGravity, kBounce, kFriction, kFloor, kFloorHeight, kWalls, kPush, kPushRandom,
    kSpin, kSeed, kShape, kReverse, kDuration, kParamCount
};
enum : u32 { kShapeAuto = 0, kShapeBox, kShapeSphere };

void declare_parameters(ParameterRegistry& p);
[[nodiscard]] const ParameterRegistry& parameters();
[[nodiscard]] const EffectInstance* find(const Layer& layer) noexcept;

inline constexpr f32 kStepsPerSecond = 60.0f;
inline constexpr u32 kMaxSeconds = 20;

/// Um corpo no começo: caixa orientada no mundo (px).
struct BodyDesc {
    Vec3 center{};
    Quat rotation = Quat::identity();
    Vec3 half{50.0f, 50.0f, 50.0f};
    u32 sphere = 0;
    [[nodiscard]] bool operator==(const BodyDesc& o) const noexcept;
};
struct Settings {
    f32 gravity = 2000.0f;        ///< px/s², para baixo (+Y)
    f32 bounce = 0.35f, friction = 0.5f;
    u32 floor = 1;
    f32 floorY = 0.0f;            ///< px
    f32 walls = 0.0f;             ///< px entre as paredes; 0 = sem paredes
    Vec3 wallCenter{};
    Vec3 push{};                  ///< px/s
    f32 pushRandom = 0.0f;        ///< px/s
    f32 spin = 0.0f;              ///< rad/s
    u32 seed = 1;
    [[nodiscard]] bool operator==(const Settings& o) const noexcept;
};
struct Pose { Vec3 position{}; Quat rotation = Quat::identity(); };

/// Uma simulação que avança só até o instante pedido e guarda o caminho.
class Simulation {
public:
    Simulation(std::vector<BodyDesc> bodies, const Settings& settings);
    ~Simulation();
    Simulation(const Simulation&) = delete;
    Simulation& operator=(const Simulation&) = delete;
    /// Poses de todos os corpos em `seconds` (entre dois passos, interpola).
    void sample(f64 seconds, std::vector<Pose>& out);
    [[nodiscard]] bool settled() const noexcept;
    [[nodiscard]] u32 recorded_steps() const noexcept;
    [[nodiscard]] u32 bodies() const noexcept;
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

/// Matriz do mundo que leva o objeto da pose inicial à atual.
[[nodiscard]] Mat4 delta(const BodyDesc& start, const Pose& now) noexcept;
/// Caixa orientada de `box` (espaço local) sob `world`.
[[nodiscard]] BodyDesc describe(const Mat4& world, Vec3 center, Vec3 half, bool sphere) noexcept;

/// Mesma entrada = a mesma gravação (cache das últimas simulações).
/// Seguro entre threads: `sample` roda sob a trava do cache.
void sample_cached(const std::vector<BodyDesc>& bodies, const Settings& settings, f64 seconds, std::vector<Pose>& out);
void clear_cache() noexcept;

/// LOW 60, MID 120, HIGH 250, ULTRA 400 corpos; os demais ficam parados.
void set_device_tier(DeviceTier tier) noexcept;
[[nodiscard]] u32 body_cap_for(DeviceTier tier) noexcept;
[[nodiscard]] u32 body_cap() noexcept;

/// O que o quadro precisa: a queda já começou? em que segundo dela estamos?
struct Clock {
    bool running = false;
    f64 startFrame = 0.0;    ///< tempo LOCAL (quadros) em que a pose inicial é lida
    f64 seconds = 0.0;       ///< tempo da simulação
};
[[nodiscard]] Clock clock(const Layer& layer, const EffectInstance& effect, f64 localFrames, f64 fps) noexcept;
[[nodiscard]] Settings settings(const Composition& comp, const Layer& layer, const EffectInstance& effect) noexcept;
/// O corpo deste asset é uma esfera? (automático: pelos vértices.)
[[nodiscard]] bool use_sphere(const Layer& layer, const EffectInstance& effect, const SceneAsset& asset);

/// Nós que caem sozinhos (≥ 2 malhas rígidas visíveis); vazio = o objeto
/// inteiro é um corpo só.
void part_bodies(const SceneAsset& asset, std::vector<u32>& nodes);
/// Move as partes: `nodeWorld` entra com a pose do COMEÇO da queda e sai com a
/// do instante. `world` = mundo ← cena do modelo no começo.
void apply_parts(const SceneAsset& asset, const std::vector<u32>& nodes, const Mat4& world, const Settings& settings,
                 bool sphere, f64 seconds, std::vector<Mat4>& nodeWorld);

} // namespace physics3d
} // namespace aurea::scene3d
