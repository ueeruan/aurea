// =============================================================================
//  Aurea / timeline / CameraMotion.cpp — "Movimento de câmera" (CameraMotion.hpp).
// =============================================================================
#include "aurea/timeline/CameraMotion.hpp"

#include "aurea/effects/EffectRegistry.hpp"
#include "aurea/effects/Parameter.hpp"
#include "aurea/effects/ShakeMotion.hpp"
#include "aurea/timeline/Composition.hpp"
#include "aurea/timeline/Layer.hpp"
#include "aurea/timeline/LayerWorld.hpp"

#include <algorithm>
#include <cmath>

namespace aurea::camera_motion {
namespace {

f32 value(const Layer& l, const EffectInstance& e, u32 i, f64 local) noexcept {
    const ParamSpec& spec = parameters().at(i);
    const f32 v = evaluate_param_f(l.tracks, e, i, spec, local).as_float();
    return std::isfinite(v) ? v : spec.defaultValue.as_float();
}

/// Tremor de mão: duas camadas de ruído suave, a segunda mais rápida e fraca.
f32 hand(f64 t, u32 seed, u32 axis) noexcept {
    return shake::noise(t, seed, axis, 1.0f) * 0.75f + shake::noise(t * 2.17, seed + 311u, axis, 1.0f) * 0.25f;
}

Mat4 about(Vec3 center, Quat q) noexcept {
    return Mat4::translation(center) * Mat4::from_quat(q) * Mat4::translation(-center);
}

/// Distância ao alvo depois do zoom, em múltiplos da original.
f32 dolly_factor(const Layer& l, const EffectInstance& e, f64 local) noexcept {
    return std::clamp(std::exp2(value(l, e, kDolly, local) * 0.01f), 0.05f, 20.0f);
}

} // namespace

void declare_parameters(ParameterRegistry& p) {
    p.add_float("shake", "Câmera na mão", 100.0f, 0.0f, 200.0f, kParamAnimatable | kParamPercent, "%");      // 0
    p.typed_range(0.0f, 1000.0f);
    p.add_float("shake_position", "Tremor de posição", 12.0f, 0.0f, 100.0f, kParamAnimatable | kParamPixels, "px");   // 1
    p.typed_range(0.0f, 2000.0f);
    p.add_float("shake_rotation", "Tremor de rotação", 0.8f, 0.0f, 10.0f, kParamAnimatable, "°");            // 2
    p.typed_range(0.0f, 90.0f);
    p.add_float("shake_frequency", "Velocidade do tremor", 1.2f, 0.1f, 10.0f, kParamNone, "Hz");             // 3
    p.typed_range(0.01f, 60.0f);
    p.add_int("shake_seed", "Semente", 1, 0, 9999, kParamNone);                                              // 4
    p.add_angle("orbit_angle", "Órbita", 0.0f);                                                              // 5
    p.add_float("orbit_speed", "Velocidade da órbita", 0.0f, -90.0f, 90.0f, kParamNone, "°/s");              // 6
    p.typed_range(-3600.0f, 3600.0f);
    p.add_float("orbit_height", "Elevação", 0.0f, -80.0f, 80.0f, kParamAnimatable, "°");                     // 7
    p.add_float("dolly", "Zoom de vertigem", 0.0f, -200.0f, 200.0f, kParamAnimatable | kParamPercent, "%");  // 8
    p.add_layer_ref("focus_layer", "Focar na camada");                                                       // 9
    p.add_float("focus_offset", "Ajuste do foco", 0.0f, -500.0f, 500.0f, kParamAnimatable | kParamPixels, "px");      // 10
    p.typed_range(-20000.0f, 20000.0f);
    p.add_section("camera_shake", "Câmera na mão", {kShakePosition, kShakeRotation, kShakeFrequency, kShakeSeed});
    p.add_section("camera_orbit", "Órbita e zoom", {kOrbitAngle, kOrbitSpeed, kOrbitHeight, kDolly});
    p.add_section("camera_focus", "Foco automático", {kFocusLayer, kFocusOffset});
}

const ParameterRegistry& parameters() {
    static const ParameterRegistry* reg = [] {
        auto* r = new ParameterRegistry();
        declare_parameters(*r);
        return r;
    }();
    return *reg;
}

const EffectInstance* find(const Layer& camera) noexcept {
    if (camera.kind != LayerKind::Camera || camera.effects.empty()) return nullptr;
    static const EffectTypeId type = effect_type_id(kKey);
    for (const auto& e : camera.effects) if (e.enabled && e.type == type) return &e;
    return nullptr;
}

bool animated(const Layer& camera) noexcept {
    const EffectInstance* e = find(camera);
    if (!e) return false;
    for (u32 i = 0; i < kParamCount; ++i)
        if (const Track* t = camera.tracks.find(TrackProperty::EffectParam, e->id, param_track_key(i, 0)); t && t->driven()) return true;
    return value(camera, *e, kOrbitSpeed, 0.0) != 0.0f
        || (value(camera, *e, kShake, 0.0) > 0.0f
            && (value(camera, *e, kShakePosition, 0.0) > 0.0f || value(camera, *e, kShakeRotation, 0.0) > 0.0f));
}

Mat4 apply(const Layer& camera, const EffectInstance& effect, const Mat4& world, Vec3 center, f64 localFrames, f64 fps,
           bool shake) noexcept {
    const f64 rate = fps > 0.0 && std::isfinite(fps) ? fps : 30.0;
    const f64 seconds = localFrames / rate;
    auto v = [&](u32 i) { return value(camera, effect, i, localFrames); };
    Mat4 out = world;
    const f32 yaw = static_cast<f32>(std::remainder(static_cast<f64>(v(kOrbitAngle)) + static_cast<f64>(v(kOrbitSpeed)) * seconds, 360.0)) * kDeg2Rad;
    if (yaw != 0.0f) out = about(center, Quat::from_axis_angle(Vec3{0, 1, 0}, yaw)) * out;
    if (const f32 pitch = v(kOrbitHeight) * kDeg2Rad; pitch != 0.0f) {
        const Vec3 arm = out.col[3].xyz() - center;
        // Eixo horizontal perpendicular ao braço: positivo = a câmera sobe.
        Vec3 side = Vec3{0, 1, 0}.cross(arm);
        if (side.length_sq() > 1e-6f) {
            side = side.normalized();
            // Para um grau antes do polo, onde a órbita viraria do avesso.
            const f32 now = std::asin(std::clamp(-arm.y / std::max(arm.length(), 1e-6f), -1.0f, 1.0f));
            const f32 next = std::clamp(now + pitch, -89.0f * kDeg2Rad, 89.0f * kDeg2Rad);
            out = about(center, Quat::from_axis_angle(side, next - now)) * out;
        }
    }
    if (const f32 k = dolly_factor(camera, effect, localFrames); k != 1.0f) {
        const Vec3 eye = out.col[3].xyz();
        out.col[3] = Vec4{center + (eye - center) * k, 1.0f};
    }
    const f32 amount = shake ? v(kShake) * 0.01f : 0.0f;
    if (amount > 0.0f) {
        const f64 t = seconds * static_cast<f64>(std::max(0.0f, v(kShakeFrequency)));
        const u32 seed = static_cast<u32>(std::clamp(v(kShakeSeed), 0.0f, 9999.0f));
        const f32 px = v(kShakePosition) * amount, deg = v(kShakeRotation) * amount * kDeg2Rad;
        // O empurrão não herda a escala da câmera.
        const Vec3 x = out.col[0].xyz().normalized(), y = out.col[1].xyz().normalized(), z = out.col[2].xyz().normalized();
        const Vec3 move = x * (hand(t, seed, 0) * px) + y * (hand(t, seed, 1) * px) + z * (hand(t, seed, 2) * px * 0.4f);
        const Mat4 turn = Mat4::from_quat(Quat::from_euler_zyx(hand(t, seed, 3) * deg, hand(t, seed, 4) * deg, hand(t, seed, 5) * deg * 0.6f));
        const Vec4 eye = out.col[3];
        out = out * turn;
        out.col[3] = eye + Vec4{move, 0.0f};
    }
    for (const Vec4& c : out.col) if (!std::isfinite(c.x + c.y + c.z + c.w)) return world;
    return out;
}

f32 field_of_view(const Layer& camera, const EffectInstance& effect, f32 fovY, f64 localFrames) noexcept {
    const f32 k = dolly_factor(camera, effect, localFrames);
    if (k == 1.0f) return fovY;
    return std::clamp(2.0f * std::atan(std::tan(fovY * 0.5f) / k), 1.0f * kDeg2Rad, 170.0f * kDeg2Rad);
}

f32 focus_distance(const Composition& comp, const Layer& camera, const EffectInstance& effect, const Mat4& view, f64 time) noexcept {
    if (kFocusLayer >= effect.params.size() || !effect.params[kFocusLayer].constant.ref) return -1.0f;
    const Layer* target = comp.layer(LayerId::unpack(effect.params[kFocusLayer].constant.ref));
    if (!target || target == &camera
        || !world::valid_camera_target(comp, *target, FrameIndex{static_cast<i64>(std::floor(time))})) return -1.0f;
    const f32 depth = view.transform_point(world::layer_anchor_world_3d(comp, *target, time)).z;
    const f64 local = time - static_cast<f64>(camera.start.value) + static_cast<f64>(camera.offset.value);
    const f32 d = depth + value(camera, effect, kFocusOffset, local);
    return std::isfinite(d) ? std::max(d, 1.0f) : -1.0f;
}

} // namespace aurea::camera_motion
