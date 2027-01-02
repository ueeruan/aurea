// =============================================================================
//  Ferramentas de cena 3D: Deformar 3D, Espalhar na superfície, Queda com
//  física, Movimento de câmera e Campo de força.
//
//  Declarativos: a pilha 2D não desenha nada (is_identity). Quem lê os
//  parâmetros é a cena 3D (scene3d/Deform3D, Copies3D, Physics3D) e a câmera
//  (timeline/CameraMotion), então salvar, keyframe, desfazer e copiar/colar
//  são os de qualquer efeito.
// =============================================================================
#include "BuiltinEffects.hpp"

#include "aurea/scene3d/Copies3D.hpp"
#include "aurea/scene3d/Deform3D.hpp"
#include "aurea/scene3d/ForceField3D.hpp"
#include "aurea/scene3d/Physics3D.hpp"
#include "aurea/timeline/CameraMotion.hpp"

namespace aurea::builtin {
namespace {

namespace df = scene3d::deform3d;
namespace cp = scene3d::copies3d;
namespace ph = scene3d::physics3d;
namespace cm = camera_motion;
namespace ff = scene3d::force_field3d;

class SceneTool : public Effect {
public:
    bool is_identity(const EffectEval&) const noexcept override { return true; }
    void pipelines(std::vector<PipelineKey>&, SurfaceFormat) const override {}
    Status build(EffectBuildContext&, const EffectEval&, const LayerImage& in, float, LayerImage& out) const override {
        out = in;
        return OkStatus;
    }
};

class Deform3D final : public SceneTool {
public:
    const EffectInfo& info() const noexcept override {
        static const EffectInfo i{df::kKey, "Deformar 3D", "3D", EffectClass::Domain};
        return i;
    }
    void declare_parameters(ParameterRegistry& p) const override { df::declare_parameters(p); }
    std::span<const EffectPreset> presets() const noexcept override {
        using V = EffectPresetValue;
        static constexpr V twist[]{{df::kType, 0}, {df::kAxis, 1}, {df::kAngle, 180}, {df::kAnchor, 0}};
        static constexpr V arc[]{{df::kType, 1}, {df::kAxis, 0}, {df::kAngle, 90}, {df::kAnchor, 0}};
        static constexpr V ring[]{{df::kType, 1}, {df::kAxis, 0}, {df::kAngle, 340}, {df::kAnchor, 0}};
        static constexpr V tip[]{{df::kType, 2}, {df::kAxis, 1}, {df::kStrength, 80}};
        static constexpr V jelly[]{{df::kType, 5}, {df::kStrength, 45}, {df::kSize, 60}, {df::kSpeed, 0.6f}};
        static constexpr V flag[]{{df::kType, 4}, {df::kAxis, 0}, {df::kStrength, 40}, {df::kDirection, 90}, {df::kSize, 70}, {df::kSpeed, 0.8f}};
        static constexpr V ball[]{{df::kType, 6}, {df::kStrength, 100}};
        static const EffectPreset all[]{{"deform_twist", "Torção", twist}, {"deform_arc", "Arco", arc}, {"deform_ring", "Anel", ring},
                                        {"deform_tip", "Ponta", tip}, {"deform_flag", "Bandeira", flag},
                                        {"deform_jelly", "Gelatina", jelly}, {"deform_ball", "Bola", ball}};
        return all;
    }
};

class ScatterSurface final : public SceneTool {
public:
    const EffectInfo& info() const noexcept override {
        static const EffectInfo i{cp::kSurfaceKey, "Espalhar na superfície", "3D", EffectClass::Domain};
        return i;
    }
    void declare_parameters(ParameterRegistry& p) const override { cp::declare_surface_parameters(p); }
};

class Physics3D final : public SceneTool {
public:
    const EffectInfo& info() const noexcept override {
        static const EffectInfo i{ph::kKey, "Queda com física", "3D", EffectClass::Domain};
        return i;
    }
    void declare_parameters(ParameterRegistry& p) const override { ph::declare_parameters(p); }
    std::span<const EffectPreset> presets() const noexcept override {
        using V = EffectPresetValue;
        static constexpr V fall[]{{ph::kGravity, 100}, {ph::kBounce, 25}, {ph::kFriction, 60}, {ph::kPushRandom, 60}, {ph::kSpin, 90}, {ph::kReverse, 0}};
        static constexpr V rubber[]{{ph::kGravity, 100}, {ph::kBounce, 80}, {ph::kFriction, 40}, {ph::kPushRandom, 120}, {ph::kSpin, 180}, {ph::kReverse, 0}};
        static constexpr V burst[]{{ph::kGravity, 90}, {ph::kBounce, 40}, {ph::kPush, -900, 1}, {ph::kPushRandom, 700}, {ph::kSpin, 360}, {ph::kReverse, 0}};
        static constexpr V build[]{{ph::kGravity, 100}, {ph::kBounce, 35}, {ph::kPushRandom, 200}, {ph::kSpin, 180}, {ph::kReverse, 1}, {ph::kDuration, 2}};
        static const EffectPreset all[]{{"physics_fall", "Cair", fall}, {"physics_rubber", "Borracha", rubber},
                                        {"physics_burst", "Estourar", burst}, {"physics_build", "Montar", build}};
        return all;
    }
};

class CameraMotion final : public SceneTool {
public:
    const EffectInfo& info() const noexcept override {
        static const EffectInfo i{cm::kKey, "Movimento de câmera", "3D", EffectClass::Domain};
        return i;
    }
    void declare_parameters(ParameterRegistry& p) const override { cm::declare_parameters(p); }
    std::span<const EffectPreset> presets() const noexcept override {
        using V = EffectPresetValue;
        static constexpr V hand[]{{cm::kShake, 100}, {cm::kShakePosition, 12}, {cm::kShakeRotation, 0.8f}, {cm::kShakeFrequency, 1.2f}, {cm::kOrbitSpeed, 0}};
        static constexpr V action[]{{cm::kShake, 100}, {cm::kShakePosition, 40}, {cm::kShakeRotation, 2.5f}, {cm::kShakeFrequency, 5}, {cm::kOrbitSpeed, 0}};
        static constexpr V orbit[]{{cm::kShake, 0}, {cm::kOrbitSpeed, 30}, {cm::kOrbitHeight, 15}};
        static const EffectPreset all[]{{"camera_hand", "Mão leve", hand}, {"camera_action", "Ação", action}, {"camera_orbit", "Volta completa", orbit}};
        return all;
    }
};

class ForceField3D final : public SceneTool {
public:
    const EffectInfo& info() const noexcept override {
        static const EffectInfo i{ff::kKey, "Campo de força", "3D", EffectClass::Domain};
        return i;
    }
    void declare_parameters(ParameterRegistry& p) const override { ff::declare_parameters(p); }
    std::span<const EffectPreset> presets() const noexcept override {
        using V = EffectPresetValue;
        static constexpr V magnet[]{{ff::kMode, 0}, {ff::kStrength, 100}, {ff::kGap, 0}, {ff::kOrbit, 0}, {ff::kSpin, 50}, {ff::kBounce, 35}};
        static constexpr V orbit[]{{ff::kMode, 0}, {ff::kStrength, 75}, {ff::kGap, 60}, {ff::kOrbit, 70}, {ff::kOrbitAxis, 0}, {ff::kTilt, 12}, {ff::kSpin, 40}};
        static constexpr V repel[]{{ff::kMode, 1}, {ff::kStrength, 100}, {ff::kOrbit, 0}, {ff::kSpin, 60}, {ff::kBounce, 60}};
        static constexpr V galaxy[]{{ff::kMode, 0}, {ff::kStrength, 35}, {ff::kGap, 30}, {ff::kOrbit, 120}, {ff::kOrbitAxis, 0}, {ff::kTilt, 22}, {ff::kSpin, 90}, {ff::kVariation, 90}};
        static const EffectPreset all[]{{"force_magnet", "Ímã", magnet}, {"force_orbit", "Órbita", orbit},
                                        {"force_repel", "Repelir", repel}, {"force_galaxy", "Galáxia", galaxy}};
        return all;
    }
};

} // namespace

void register_scene3d_tools(EffectRegistry& r) {
    (void)r.add(std::make_unique<Deform3D>());
    (void)r.add(std::make_unique<ScatterSurface>());
    (void)r.add(std::make_unique<Physics3D>());
    (void)r.add(std::make_unique<CameraMotion>());
    (void)r.add(std::make_unique<ForceField3D>());
}

} // namespace aurea::builtin
