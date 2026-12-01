#include "BuiltinEffects.hpp"

#include <algorithm>
#include <array>
#include <cmath>

namespace aurea::builtin {
namespace {

constexpr u32 kTrailSamples = 3;
constexpr f32 kRadiansPerDegree = 0.017453292519943295f;
constexpr u32 kMaxVectorBlocks = 12000;

enum Parameter : u32 {
    kFrames, kFrameOffset, kMinVelocity, kMaxVelocity, kMotionAngle, kMotionSize,
    kAmount, kTrails, kDisplacement, kChromatic, kChromaticOffset, kPremultiply,
    kVelocityThreshold, kDisplaceThreshold, kCount,
};

[[nodiscard]] f32 bounded(f32 value, f32 low, f32 high, f32 fallback) noexcept {
    return std::clamp(std::isfinite(value) ? value : fallback, low, high);
}

[[nodiscard]] std::array<i32, kTrailSamples> sample_offsets(const EffectEval& e) noexcept {
    const i32 frames = static_cast<i32>(std::lround(bounded(e.f(kFrames), 3, 50, 14)));
    const i32 shift = static_cast<i32>(std::lround(bounded(e.f(kFrameOffset), -50, 50, 0)));
    const i32 direction = shift < 0 ? 1 : -1;
    const f32 trails = bounded(e.f(kTrails), 0, 100, 65) * 0.01f;
    const i32 span = 1 + static_cast<i32>(std::lround((frames - 1) * trails));
    // The adjacent frame measures velocity. Even at long trail lengths the
    // history is sampled sparsely, with at most two other textures.
    return {direction, direction * (std::abs(shift) + 1 + span / 2),
            direction * (std::abs(shift) + span)};
}

class AureaMosh final : public Effect {
public:
    [[nodiscard]] const EffectInfo& info() const noexcept override {
        static const EffectInfo info{"aurea.glitch.aurea_mosh", "AureaMosh", "Glitch", EffectClass::Temporal};
        return info;
    }

    void declare_parameters(ParameterRegistry& p) const override {
        constexpr u32 anim = kParamAnimatable;
        constexpr u32 percent = anim | kParamPercent;
        p.add_int("frames", "Alcance em quadros", 14, 3, 50, anim | kParamFrames);
        p.add_int("frame_offset", "Deslocamento de quadros", 0, -50, 50, anim | kParamFrames);
        p.add_float("min_velocity", "Velocidade mínima", 1.0f, 0.0f, 100.0f, anim, "px/f");
        p.add_float("max_velocity", "Velocidade máxima", 72.0f, 0.0f, 200.0f, anim, "px/f");
        p.add_angle("motion_angle", "Ângulo do rastro", 0.0f);
        p.add_float("motion_size", "Tamanho do movimento", 100.0f, 25.0f, 300.0f, percent, "%");
        p.add_float("amount", "Intensidade", 80.0f, 0.0f, 100.0f, percent, "%");
        p.add_float("trails", "Comprimento do rastro", 65.0f, 0.0f, 100.0f, percent, "%");
        p.add_float("displacement", "Distorção", 120.0f, 0.0f, 400.0f, percent, "%");
        p.add_float("chromatic", "Separação cromática", 18.0f, 0.0f, 100.0f, percent, "%");
        p.add_angle("chromatic_offset", "Ângulo cromático", 0.0f);
        p.add_bool("premultiply", "Limitar à área visível", true);
        p.add_float("velocity_threshold", "Sensibilidade do movimento", 55.0f, 0.0f, 100.0f, percent, "%");
        p.add_float("displace_threshold", "Limiar de distorção", 0.0f, 0.0f, 100.0f, percent, "%");
        p.add_section("motion", "Movimento", {kMinVelocity, kMaxVelocity, kMotionAngle, kMotionSize,
                                               kVelocityThreshold, kDisplaceThreshold}, kInvalidIndex, false);
        p.add_section_range("color", "Cor e transparência", kChromatic, kPremultiply, kInvalidIndex, false);
    }

    [[nodiscard]] std::span<const EffectPreset> presets() const noexcept override {
        static constexpr EffectPresetValue balanced[] = {
            {kFrames, 14}, {kFrameOffset, 0}, {kMinVelocity, 1}, {kMaxVelocity, 72}, {kMotionAngle, 0},
            {kMotionSize, 100}, {kAmount, 80}, {kTrails, 65}, {kDisplacement, 120}, {kChromatic, 18},
            {kChromaticOffset, 0}, {kPremultiply, 1}, {kVelocityThreshold, 55}, {kDisplaceThreshold, 0},
        };
        static constexpr EffectPresetValue fine[] = {
            {kFrames, 8}, {kMinVelocity, 1}, {kMotionSize, 65}, {kAmount, 65}, {kTrails, 42},
            {kDisplacement, 80}, {kChromatic, 6},
        };
        static constexpr EffectPresetValue heavy[] = {
            {kFrames, 28}, {kMinVelocity, 1}, {kMotionSize, 160}, {kAmount, 95}, {kTrails, 90},
            {kDisplacement, 230}, {kChromatic, 42},
        };
        static constexpr EffectPresetValue staccato[] = {
            {kFrames, 9}, {kMinVelocity, 5}, {kMotionSize, 185}, {kAmount, 95}, {kTrails, 30},
            {kDisplacement, 245}, {kChromatic, 26},
        };
        static constexpr EffectPresetValue slow[] = {
            {kFrames, 38}, {kMinVelocity, 0.5f}, {kMotionSize, 50}, {kAmount, 72}, {kTrails, 83},
            {kDisplacement, 60}, {kChromatic, 12},
        };
        static const EffectPreset all[] = {
            {"aurea_mosh_balanced", "Equilibrado", balanced},
            {"aurea_mosh_fine", "Rastro fino", fine},
            {"aurea_mosh_heavy", "Derretimento intenso", heavy},
            {"aurea_mosh_staccato", "Glitch marcado", staccato},
            {"aurea_mosh_slow", "Rastro lento", slow},
        };
        return all;
    }

    [[nodiscard]] bool is_identity(const EffectEval& e) const noexcept override {
        if (!e.values || e.count < kCount) return true;
        const f32 lo = bounded(e.f(kMinVelocity), 0, 100, 1);
        const f32 hi = bounded(e.f(kMaxVelocity), 0, 200, 72);
        return bounded(e.f(kAmount), 0, 100, 80) < 0.001f || lo >= hi;
    }

    [[nodiscard]] bool wants_neighbors() const noexcept override { return true; }

    [[nodiscard]] u32 temporal_neighbors(const EffectEval& e, i32* offsets) const noexcept override {
        if (!offsets || is_identity(e)) return 0;
        u32 count = 0;
        for (const i32 offset : sample_offsets(e))
            if (std::find(offsets, offsets + count, offset) == offsets + count) offsets[count++] = offset;
        return count;
    }

    void pipelines(std::vector<PipelineKey>& out, SurfaceFormat work) const override {
        out.push_back(PipelineKey::fullscreen(ShaderId::effects_aurea_mosh_vectors_frag, work));
        out.push_back(PipelineKey::fullscreen(ShaderId::effects_aurea_mosh_frag, work));
    }

    Status build(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& input,
                 f32, LayerImage& out) const override {
        if (!input.valid()) return Errc::InvalidArgument;
        out = input;
        if (is_identity(e)) return OkStatus;

        const auto offsets = sample_offsets(e);
        auto neighbor = [&](i32 offset) -> const LayerImage* {
            for (const auto& frame : ctx.neighbors())
                if (frame.offset == offset && frame.image.valid()) return &frame.image;
            return nullptr;
        };
        const LayerImage* adjacent = neighbor(offsets[0]);
        if (!adjacent) return OkStatus;
        const LayerImage* nearFrame = neighbor(offsets[1]);
        if (!nearFrame) nearFrame = adjacent;
        const LayerImage* farFrame = neighbor(offsets[2]);
        if (!farFrame) farFrame = nearFrame;

        const f32 width = std::max(input.region.w, 1.0f);
        const f32 height = std::max(input.region.h, 1.0f);
        const f32 size = bounded(e.f(kMotionSize), 25, 300, 100) * 0.01f;
        const f32 lo = bounded(e.f(kMinVelocity), 0, 100, 1);
        const f32 hi = bounded(e.f(kMaxVelocity), 0, 200, 72);
        const f32 reach = std::min(hi, std::max(3.0f, 22.0f * size));
        const f32 block = std::max(9.0f + 5.0f * size, std::sqrt(width * height / kMaxVectorBlocks));
        const u32 bw = std::clamp(static_cast<u32>(std::ceil(width / block)), 1u, input.width);
        const u32 bh = std::clamp(static_cast<u32>(std::ceil(height / block)), 1u, input.height);
        const auto uv = [&](const LayerImage& frame) { return ctx.uv_map(input.region, frame.region); };
        const f32 alphaAware = e.b(kPremultiply) ? 1.0f : 0.0f;
        const f32 sensitivity = bounded(e.f(kVelocityThreshold), 0, 100, 55) * 0.01f;
        const struct {
            Vec4 adjacentMap;
            Vec4 metric;     // uv per source pixel, coarse search reach, patch radius
            Vec4 controls;   // minimum/maximum velocity, alpha awareness, sensitivity
        } analysis{uv(*adjacent), {1.0f / width, 1.0f / height, reach, block * 0.38f}, {lo, hi, alphaAware, sensitivity}};
        const FGTexture vectors = ctx.texture("aurea-mosh-vectors", bw, bh);
        if (ctx.fullscreen_pass("aurea-mosh-vectors", PassStage::Effects, vectors, ShaderId::effects_aurea_mosh_vectors_frag,
                                {PassTexture{input.texture}, PassTexture{adjacent->texture}},
                                &analysis, sizeof(analysis)) == kInvalidIndex)
            return Errc::PipelineCompileFailed;

        const f32 angle = bounded(e.f(kMotionAngle), -36000, 36000, 0) * kRadiansPerDegree;
        const f32 ca = bounded(e.f(kChromaticOffset), -36000, 36000, 0) * kRadiansPerDegree;
        const f32 amount = bounded(e.f(kAmount), 0, 100, 80) * 0.01f;
        const f32 trails = bounded(e.f(kTrails), 0, 100, 65) * 0.01f;
        const f32 displacement = bounded(e.f(kDisplacement), 0, 400, 120) * 0.01f;
        const f32 displaceThreshold = bounded(e.f(kDisplaceThreshold), 0, 100, 0) * 0.01f;
        const f32 chromatic = bounded(e.f(kChromatic), 0, 100, 18) * 0.01f;
        const f32 nearAge = (nearFrame == adjacent) ? 1.0f : std::sqrt(static_cast<f32>(std::abs(offsets[1])));
        const f32 farAge = (farFrame == nearFrame) ? nearAge : std::sqrt(static_cast<f32>(std::abs(offsets[2])));
        const struct {
            Vec4 nearMap;
            Vec4 farMap;
            Vec4 metric;    // uv per pixel and vector encoding scale
            Vec4 rotation;  // cosine/sine of motion and chromatic direction
            Vec4 blend;     // intensity, near and far warp distances, far trail mix
            Vec4 color;     // chromatic strength, alpha awareness, displacement threshold
        } composite{uv(*nearFrame), uv(*farFrame), analysis.metric,
                    {std::cos(angle), std::sin(angle), std::cos(ca), std::sin(ca)},
                    {amount, nearAge * displacement, farAge * displacement, farFrame == nearFrame ? 0.0f : trails * 0.72f},
                    {chromatic, alphaAware, displaceThreshold, 0}};
        out = LayerImage{ctx.texture("aurea-mosh", input.width, input.height), input.region, input.width, input.height};
        if (ctx.fullscreen_pass("aurea-mosh", PassStage::Effects, out.texture, ShaderId::effects_aurea_mosh_frag,
                                {PassTexture{input.texture}, PassTexture{nearFrame->texture}, PassTexture{farFrame->texture},
                                 PassTexture{vectors}}, &composite, sizeof(composite)) == kInvalidIndex)
            return Errc::PipelineCompileFailed;
        return OkStatus;
    }
};

} // namespace

void register_aurea_mosh_effect(EffectRegistry& registry) {
    (void)registry.add(std::make_unique<AureaMosh>());
}

} // namespace aurea::builtin
