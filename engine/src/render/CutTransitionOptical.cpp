#include "CutTransitionOptical.hpp"
#include "CutTransitionCamera.hpp"

#include "aurea/effects/EffectRegistry.hpp"

#include <algorithm>
#include <cmath>
#include <iterator>

namespace aurea::cut_transition {
namespace {

#include "CutTransitionOpticalProfiles.inc"
#include "CutTransitionCameraProfile.inc"

class CutEffectResources final : public EffectResources {
public:
    explicit CutEffectResources(EffectResources& parent) noexcept : parent_(parent) {}

    TextureHandle curve_lut(const CurveData& curve) noexcept override { return parent_.curve_lut(curve); }

    TextureHandle data_texture(u64 key, const Vec4* data, u32 width, u32 height) noexcept override {
        // A transition is built after the frame has flushed its planned uploads.
        return parent_.upload_effect_data(key, data, width, height);
    }

private:
    EffectResources& parent_;
};

OpticalValues values_at(const OpticalTrack& track, f32 distance) noexcept {
    const auto keys = track.keys;
    const auto after = std::upper_bound(keys.begin(), keys.end(), distance,
        [](f32 t, const OpticalKey& key) { return t < key.distance; });
    if (after == keys.begin()) return keys.front().values;
    if (after == keys.end()) return keys.back().values;
    const OpticalKey& before = *(after - 1);
    const f32 t = (distance - before.distance) / (after->distance - before.distance);
    auto out = before.values;
    constexpr u16 continuous[] = {0xfff, 0x007, 0x007, 0x0bf, 0x0ff, 0x003, 0x00f, 0x03f, 0x0ff, 0xfff};
    static_assert(std::size(continuous) == static_cast<usize>(OpticalEffect::Count));
    const u16 mask = continuous[static_cast<u8>(track.effect)];
    for (usize i = 0; i < out.size(); ++i)
        if (mask & (u16{1u} << i)) out[i] = std::lerp(before.values[i], after->values[i], t);
    return out;
}

bool build_lens(EffectBuildContext& ctx, const OpticalValues& v, const LayerImage& plate,
                const LayerImage& input, LayerImage& out) noexcept {
    if (v[2] <= 0.001f) return true;
    const f32 width = plate.region.w, height = plate.region.h;
    const f32 diameter = v[4] == 1.0f ? height : v[4] == 2.0f ? std::hypot(width, height) : width;
    // The shared optical shader reads the chosen axis in world.z. It evaluates
    // the full plate and uses inputRegion to read the preceding effect's extent.
    const Vec4 uniforms[] = {
        EffectBuildContext::uv_map(plate.region, input.region), {},
        {v[0] * width, v[1] * height, v[2], v[3]}, {2, v[5], 0, 0},
        {input.region.x, input.region.y, input.region.w, input.region.h},
        {width, height, diameter, 0}, {},
    };
    const FGTexture texture = ctx.texture("cut-lens", plate.width, plate.height);
    if (ctx.fullscreen_pass("cut-lens", PassStage::Effects, texture, ShaderId::effects_optical_frag,
                            {PassTexture{input.texture, {}, CommonSampler::LinearBorder}},
                            uniforms, sizeof(uniforms)) == kInvalidIndex) return false;
    out = {texture, plate.region, plate.width, plate.height};
    return true;
}

bool build_twirl(EffectBuildContext& ctx, const OpticalValues& v, const LayerImage& plate,
                 const LayerImage& input, LayerImage& out) noexcept {
    if (v[2] <= 0.0f || std::fabs(v[3]) < 0.01f) return true;
    const f32 width = plate.region.w, height = plate.region.h;
    // The radius measured by the imported transition follows the frame diagonal.
    const f32 radius = v[2] * 0.00881f * std::hypot(width, height) / height;
    const Vec4 uniforms[] = {
        EffectBuildContext::uv_map(plate.region, input.region), {1.0f / width, 1.0f / height, 0, 0},
        {v[0], v[1], radius, v[3] * kDeg2Rad}, {1, 1, 0, 0}, {}, {}, {},
    };
    const FGTexture texture = ctx.texture("cut-twirl", plate.width, plate.height);
    if (ctx.fullscreen_pass("cut-twirl", PassStage::Effects, texture, ShaderId::effects_swirl_frag,
                            {PassTexture{input.texture, {}, CommonSampler::LinearBorder}},
                            uniforms, sizeof(uniforms)) == kInvalidIndex) return false;
    out = {texture, plate.region, plate.width, plate.height};
    return true;
}

bool build_bulge(EffectBuildContext& ctx, const OpticalValues& v, const LayerImage& plate,
                 const LayerImage& input, LayerImage& out) noexcept {
    if (v[2] <= 0.0f || v[3] <= 0.0f || std::fabs(v[4]) < 0.0001f) return true;
    const f32 width = plate.region.w, height = plate.region.h;
    const f32 rx = v[2] * width, ry = v[3] * height;
    const f32 taper = v[5] * std::hypot(width, height) / std::max(std::hypot(rx, ry), 1.0f);
    const Vec4 uniforms[] = {
        EffectBuildContext::uv_map(plate.region, input.region), {1.0f / width, 1.0f / height, 0, 0},
        {v[0], v[1], v[2], v[3]}, {v[4], taper, v[6], 0}, {0, 0, 0, 1}, {}, {},
    };
    const FGTexture texture = ctx.texture("cut-bulge", plate.width, plate.height);
    if (ctx.fullscreen_pass("cut-bulge", PassStage::Effects, texture, ShaderId::effects_bulge_frag,
                            {PassTexture{input.texture, {}, CommonSampler::LinearBorder}},
                            uniforms, sizeof(uniforms)) == kInvalidIndex) return false;
    out = {texture, plate.region, plate.width, plate.height};
    return true;
}

bool build_ring_refraction(EffectBuildContext& ctx, const OpticalValues& v, const LayerImage& plate,
                           const LayerImage& input, LayerImage& out) noexcept {
    if (v[2] <= 0.0f || v[3] <= 0.0f || v[5] <= 0.0f || v[6] <= 1.0f) return true;
    const f32 width = plate.region.w, height = plate.region.h;
    const Vec4 uniforms[] = {
        EffectBuildContext::uv_map(plate.region, input.region), {},
        {v[0] * width, v[1] * height, v[2] * height, v[3] * height},
        {3, v[4] * height, v[5], v[6]}, {input.region.x, input.region.y, input.region.w, input.region.h},
        {width, height, v[7], 0}, {},
    };
    const FGTexture texture = ctx.texture("cut-ring-refraction", plate.width, plate.height);
    if (ctx.fullscreen_pass("cut-ring-refraction", PassStage::Effects, texture, ShaderId::effects_optical_frag,
                            {PassTexture{input.texture, {}, CommonSampler::LinearMirror}},
                            uniforms, sizeof(uniforms)) == kInvalidIndex) return false;
    out = {texture, plate.region, plate.width, plate.height};
    return true;
}

bool build_chromatic(EffectBuildContext& ctx, const OpticalValues& v, const LayerImage& plate,
                     const LayerImage& input, LayerImage& out) noexcept {
    if (v[0] * plate.height <= .01f || v[2] <= 0.0f) return true;
    const f32 direction = v[1] * kDeg2Rad;
    CutUniforms uniforms{};
    uniforms.motion[0] = EffectBuildContext::uv_map(plate.region, input.region);
    uniforms.motion[1] = {v[6], v[7], v[8], v[5] * .01f};
    uniforms.motion[2] = {v[9], v[10], v[11], 0.0f};
    uniforms.geometry = {0, .5f / input.width, .5f / input.height, 1.0f};
    uniforms.glitch = {13, v[2] * .01f, 0, 0};
    uniforms.controls = {v[3], v[4], std::sin(direction) * v[0] * plate.region.h / plate.region.w,
                        -std::cos(direction) * v[0]};
    const FGTexture texture = ctx.texture("cut-chromatic", plate.width, plate.height);
    if (ctx.fullscreen_pass("cut-chromatic", PassStage::Effects, texture, ShaderId::effects_cut_transition_frag,
                            {PassTexture{input.texture, {}, CommonSampler::LinearBorder}},
                            &uniforms, sizeof(uniforms)) == kInvalidIndex) return false;
    out = {texture, plate.region, plate.width, plate.height};
    return true;
}

std::array<ParamValue, 7> transform_params(const OpticalValues& v) noexcept {
    return {ParamValue::vec2(v[0], v[1]), ParamValue::vec2(v[2], v[3]), ParamValue::vec2(v[4], v[5]),
            ParamValue::scalar(v[6]), ParamValue::scalar(v[7]), ParamValue::scalar(v[8]),
            ParamValue::scalar(v[9])};
}

bool moving_transform(const OpticalTrack& track, f32 start, f32 end) noexcept {
    const auto first = values_at(track, start);
    const auto last = values_at(track, end);
    for (usize i = 0; i < 10; ++i)
        if (std::fabs(first[i] - last[i]) > 1e-5f) return true;
    return false;
}

bool transform_at(const Effect& transform, const OpticalTrack& track, f32 phase,
                  const LayerPlacement& placement, Mat4& matrix, f32& opacity) noexcept {
    auto values = values_at(track, phase);
    const f32 skew = std::clamp(values[8], -85.0f, 85.0f);
    values[8] = 0.0f;
    const auto params = transform_params(values);
    EffectEval e;
    e.effect = &transform;
    e.values = params.data();
    e.count = static_cast<u32>(params.size());
    e.placement = &placement;
    if (!transform.fold_into_composite(e, matrix, opacity)) return false;
    if (std::fabs(skew) > 1e-4f) {
        // Measured cut transforms shear vertically in the rotated skew-axis
        // space, after scale and rotation around the translated pivot.
        const f32 axis = values[9] * kDeg2Rad;
        const Vec3 z{0.0f, 0.0f, 1.0f};
        const Vec3 pivot{values[2] * placement.layerWidth, values[3] * placement.layerHeight, 0.0f};
        const Mat4 intoAxis = Mat4::from_quat(Quat::from_axis_angle(z, axis));
        const Mat4 fromAxis = Mat4::from_quat(Quat::from_axis_angle(z, -axis));
        Mat4 shear = Mat4::identity();
        shear.col[0].y = std::tan(skew * kDeg2Rad);
        matrix = Mat4::translation(pivot) * fromAxis * shear * intoAxis
               * Mat4::translation(Vec3{-pivot.x, -pivot.y, 0.0f}) * matrix;
    }
    return true;
}

bool affine_rows(const Mat4& matrix, const Rect& region, const Rect& source, f32 opacity, Vec4* out) noexcept {
    const f32 a = matrix.col[0].x, b = matrix.col[0].y, c = matrix.col[1].x, d = matrix.col[1].y;
    const f32 tx = region.x - matrix.col[3].x, ty = region.y - matrix.col[3].y;
    const f32 determinant = a * d - b * c;
    if (std::fabs(determinant) < 1e-9f) return false;
    const f32 inverseX = 1.0f / (determinant * source.w);
    const f32 inverseY = 1.0f / (determinant * source.h);
    out[0] = {d * region.w * inverseX, -c * region.h * inverseX,
              (d * tx - c * ty) * inverseX - source.x / source.w, opacity};
    out[1] = {-b * region.w * inverseY, a * region.h * inverseY,
              (a * ty - b * tx) * inverseY - source.y / source.h, 0.0f};
    return true;
}

bool build_transform_exposure(EffectBuildContext& ctx, const EffectRegistry& registry,
                              const OpticalTrack& track, f32 start, f32 end, const LayerPlacement& placement,
                              const LayerImage& plate, const LayerImage& input, Vec2 tileExtent, bool moving,
                              LayerImage& out) noexcept {
    const auto* transform = registry.find(effect_type_id(effect_keys::kTransform));
    if (!transform) return false;
    CutUniforms uniforms{};
    const usize taps = moving ? 5 : 1;
    for (usize i = 0; i < taps; ++i) {
        const f32 phase = std::lerp(start, end, (static_cast<f32>(i) + .5f) / static_cast<f32>(taps));
        Mat4 matrix;
        f32 opacity;
        if (!transform_at(*transform, track, phase, placement, matrix, opacity)) return false;
        // A singular shutter sample has zero coverage. Its rows start at zero.
        (void)affine_rows(matrix, plate.region, input.region, opacity, uniforms.motion + 2 * i);
    }
    uniforms.geometry = {0, .5f / input.width, .5f / input.height, static_cast<f32>(taps)};
    uniforms.controls = {tileExtent.x, tileExtent.y, track.wrapsTiles ? 1.0f : 0.0f, 0};
    uniforms.glitch.x = 11.0f;  // sampled Transform path in cut_transition.frag
    const FGTexture texture = ctx.texture("cut-transform-exposure", plate.width, plate.height);
    if (ctx.fullscreen_pass("cut-transform-exposure", PassStage::Effects, texture,
                            ShaderId::effects_cut_transition_frag,
                            {PassTexture{input.texture, {}, CommonSampler::LinearClamp}},
                            &uniforms, sizeof(uniforms)) == kInvalidIndex) return false;
    out = {texture, plate.region, plate.width, plate.height};
    return true;
}

bool build_periodic_pan(EffectBuildContext& ctx, const EffectRegistry& registry,
                        std::span<const OpticalTrack> tracks, bool incoming, f32 distance, f32 sideFrames,
                        const LayerPlacement& placement, const LayerImage& plate, FGTexture target) noexcept {
    if (tracks.size() < 4 || tracks[0].effect != OpticalEffect::Transform ||
        tracks[1].effect != OpticalEffect::MotionTile || tracks[2].effect != OpticalEffect::MotionTile)
        return false;
    const auto* transform = registry.find(effect_type_id(effect_keys::kTransform));
    if (!transform) return false;
    CutUniforms uniforms{};
    Mat4 beforeTile;
    f32 beforeOpacity;
    if (!transform_at(*transform, tracks[0], distance, placement, beforeTile, beforeOpacity) ||
        !affine_rows(beforeTile, plate.region, plate.region, beforeOpacity, uniforms.motion + 10)) return false;

    const auto firstTile = values_at(tracks[1], distance), secondTile = values_at(tracks[2], distance);
    const auto tile_uniform = [](const OpticalValues& v) {
        return Vec4{v[0], v[1], 100.0f / std::max(1.0f, v[2]), 100.0f / std::max(1.0f, v[3])};
    };
    uniforms.motion[12] = tile_uniform(firstTile);
    uniforms.controls = tile_uniform(secondTile);
    uniforms.glitch = {12, firstTile[6], secondTile[6], 0};

    const auto pan_transform_at = [&](const OpticalTrack& track, f32 phase, Mat4& matrix, f32& opacity) {
        if (phase >= track.keys.front().distance || track.keys.size() == 1)
            return transform_at(*transform, track, phase, placement, matrix, opacity);

        // The last outgoing frame's shutter continues toward the cut. Extend
        // its measured velocity while sampling only this frame's composition.
        const auto& first = track.keys[0];
        const auto& next = track.keys[1];
        OpticalKey edge = first;
        const f32 t = (phase - first.distance) / (next.distance - first.distance);
        for (usize i = 0; i < 10; ++i)
            edge.values[i] = std::lerp(first.values[i], next.values[i], t);
        return transform_at(*transform, {track.effect, {&edge, 1}}, phase, placement, matrix, opacity);
    };

    constexpr usize shutterKnots = 5;
    const f32 degreesToSide = (incoming ? 1.0f : -1.0f) / (360.0f * sideFrames);
    for (usize sample = 0; sample < shutterKnots; ++sample) {
        const f32 tap = static_cast<f32>(sample) / static_cast<f32>(shutterKnots - 1);
        Mat4 afterTile = Mat4::identity();
        f32 opacity = 1.0f;
        for (const auto& track : tracks.subspan(3)) {
            if (track.effect != OpticalEffect::Transform || track.keys.empty()) return false;
            const auto v = values_at(track, distance);
            Mat4 transformMatrix;
            f32 stageOpacity;
            const f32 phase = distance + (v[11] + v[10] * tap) * degreesToSide;
            if (!pan_transform_at(track, phase, transformMatrix, stageOpacity)) return false;
            afterTile = transformMatrix * afterTile;
            opacity *= stageOpacity;
        }
        if (!affine_rows(afterTile, plate.region, plate.region, opacity,
                         uniforms.motion + 2 * sample)) return false;
    }
    const f32 shiftX = (uniforms.motion[8].z - uniforms.motion[0].z) * static_cast<f32>(plate.width);
    const f32 shiftY = (uniforms.motion[9].z - uniforms.motion[1].z) * static_cast<f32>(plate.height);
    const f32 taps = std::clamp(std::ceil(std::hypot(shiftX, shiftY) / 3.0f), 1.0f, 25.0f);
    uniforms.geometry = {0, .5f / plate.width, .5f / plate.height, taps};
    return ctx.fullscreen_pass("cut-periodic-pan", PassStage::Composite, target,
                               ShaderId::effects_cut_transition_frag,
                               {PassTexture{plate.texture, {}, CommonSampler::LinearClamp}},
                               &uniforms, sizeof(uniforms)) != kInvalidIndex;
}

bool build_registered(EffectBuildContext& ctx, const EffectRegistry& registry, OpticalEffect kind,
                      const OpticalValues& v, const LayerPlacement& placement,
                      const LayerImage& input, LayerImage& out) noexcept {
    const char* key = nullptr;
    std::array<ParamValue, 7> params{};
    u32 count = 0;
    if (kind == OpticalEffect::Transform) {
        key = effect_keys::kTransform;
        params = transform_params(v);
        count = static_cast<u32>(params.size());
    } else if (kind == OpticalEffect::RadialBlur) {
        key = "aurea.blur.radial_blur_reference";
        params = {ParamValue::scalar(v[0]), ParamValue::vec2(v[1], v[2]), ParamValue::scalar(v[3]),
                  ParamValue::scalar(v[4]), ParamValue::scalar(v[5])};
        count = 5;
    } else {
        return false;
    }
    const auto* effect = registry.find(effect_type_id(key));
    if (!effect) return false;
    CutEffectResources resources(ctx.resources());
    EffectEval eval;
    eval.effect = effect;
    eval.resources = &resources;
    eval.values = params.data();
    eval.count = count;
    eval.texelScale = input.texel_scale_x();
    eval.placement = &placement;
    if (effect->is_identity(eval)) return true;
    effect->resolve_resources(eval);
    return effect->build(ctx, eval, input, 0.0f, out).ok();
}

} // namespace

const OpticalProfile* optical_profile(u32 id) noexcept {
    if (!id) return nullptr;
    if (id == kCameraFlightProfile.id) return &kCameraFlightProfile;
    for (const auto& profile : kOpticalProfiles)
        if (profile.id == id) return &profile;
    return nullptr;
}

std::pair<u32, u32> optical_cut_lengths(u32 id, u32 longerSide) noexcept {
    const auto* profile = optical_profile(id);
    if (!profile) return {longerSide, longerSide};
    const u32 nominal = std::max(profile->outgoingFrames, profile->incomingFrames);
    const auto scale = [=](u32 frames) {
        return static_cast<u32>((static_cast<u64>(frames) * longerSide + nominal / 2u) / nominal);
    };
    return {scale(profile->outgoingFrames), scale(profile->incomingFrames)};
}

bool build_optical_cut(EffectBuildContext& ctx, const EffectRegistry& registry,
                       const OpticalProfile& profile, bool incoming, f32 distance, f32 sideFrames,
                       const LayerImage& composition, FGTexture target) noexcept {
    const auto tracks = incoming ? profile.incoming : profile.outgoing;
    if (profile.id == kCameraFlightProfile.id && tracks.size() == 5) {
        return build_camera_flight_cut(ctx, composition, target,
            values_at(tracks[0], distance), values_at(tracks[1], distance), values_at(tracks[2], distance),
            values_at(tracks[3], distance), values_at(tracks[4], distance));
    }
    LayerPlacement placement;
    placement.layerWidth = placement.compWidth = static_cast<u32>(composition.region.w);
    placement.layerHeight = placement.compHeight = static_cast<u32>(composition.region.h);
    if (profile.id == 680)
        return build_periodic_pan(ctx, registry, tracks, incoming, distance, sideFrames, placement, composition, target);
    LayerImage current = composition;
    const f32 shutterDegreesToSide = (incoming ? 1.0f : -1.0f) / (360.0f * sideFrames);
    for (const auto& track : tracks) {
        if (track.keys.empty()) continue;
        const auto values = values_at(track, std::clamp(distance, 0.0f, 1.0f));
        LayerImage output = current;
        bool ok;
        if (track.effect == OpticalEffect::Twirl) {
            ok = build_twirl(ctx, values, composition, current, output);
        } else if (track.effect == OpticalEffect::Bulge) {
            ok = build_bulge(ctx, values, composition, current, output);
        } else if (track.effect == OpticalEffect::RingRefraction) {
            ok = build_ring_refraction(ctx, values, composition, current, output);
        } else if (track.effect == OpticalEffect::Chromatic) {
            ok = build_chromatic(ctx, values, composition, current, output);
        } else if (track.effect == OpticalEffect::Lens) {
            ok = build_lens(ctx, values, composition, current, output);
        } else if (track.effect == OpticalEffect::Transform) {
            const f32 start = distance + values[11] * shutterDegreesToSide;
            const f32 end = start + values[10] * shutterDegreesToSide;
            const bool moving = values[10] > 0.0f && moving_transform(track, start, end);
            const bool hasTrackExtent = track.tileExtent.x > 0.0f && track.tileExtent.y > 0.0f;
            const Vec2 extent = hasTrackExtent ? track.tileExtent : profile.mirroredTransformExtent;
            const bool needsStillTiles = hasTrackExtent && (extent.x > 1.0f || extent.y > 1.0f);
            if (moving || needsStillTiles || std::fabs(values[8]) > 1e-4f) {
                ok = build_transform_exposure(ctx, registry, track, moving ? start : distance,
                                              moving ? end : distance, placement, composition, current, extent,
                                              moving, output);
            } else {
                ok = build_registered(ctx, registry, track.effect, values, placement, current, output);
            }
        } else {
            ok = build_registered(ctx, registry, track.effect, values, placement, current, output);
        }
        if (!ok) return false;
        current = output;
    }
    // The transition replaces the adjustment input. Compositing it over
    // the unwarped plate revealed stationary copies along transformed edges.
    const Vec4 map = EffectBuildContext::uv_map(composition.region, current.region);
    return ctx.fullscreen_pass("cut-optics-result", PassStage::Composite, target, ShaderId::common_copy_frag,
                               {PassTexture{current.texture, {}, CommonSampler::LinearBorder}},
                               &map, sizeof(map)) != kInvalidIndex;
}

} // namespace aurea::cut_transition
