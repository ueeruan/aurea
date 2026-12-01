#include "BuiltinEffects.hpp"
#include "aurea/timeline/Layer.hpp"

#include <algorithm>
#include <array>
#include <cmath>

namespace aurea::builtin {
namespace {

constexpr u32 kTrailSamples = 4;
constexpr u32 kBufferEdge = 640;
constexpr i32 kMaxTrailFrames = 400;
static_assert(kTrailSamples <= kMaxTemporalNeighbors);

f32 bounded(f32 value, f32 minimum, f32 maximum, f32 fallback) noexcept {
    return std::clamp(std::isfinite(value) ? value : fallback, minimum, maximum);
}

class PixelGalatic final : public Effect {
public:
    enum : u32 {
        kTrailFrames, kTrailFade, kBufferSize, kUniformBlocks, kBlockX, kBlockY, kDriftX, kDriftY,
        kChromaticOffset, kNoiseIntensity, kNoiseLength, kPreTrailNoise, kMotionOnlyNoise,
        kBlendWithSource, kMotionThreshold, kMotionFeather, kMaskPreview, kMix, kCount
    };

    const EffectInfo& info() const noexcept override {
        static const EffectInfo info{"aurea.stylize.pixel_galatic", "PixelGalatic", "Glitch", EffectClass::Temporal};
        return info;
    }

    void declare_parameters(ParameterRegistry& p) const override {
        constexpr u16 percent = kParamAnimatable | kParamPercent;
        constexpr u16 pixels = kParamAnimatable | kParamPixels;
        constexpr u16 frames = kParamAnimatable | kParamFrames;
        p.add_int("trail_frames", "Duração do rastro", 18, 2, kMaxTrailFrames, frames);
        p.add_float("trail_fade", "Dissipação", 27, 0, 100, percent, "%");
        p.add_float("buffer_size", "Resolução do rastro", 30, 5, 100, percent, "%");
        p.add_bool("block_size_uniform", "Blocos quadrados", true);
        p.add_float("block_size_x", "Largura dos blocos", 28, 1, 512, pixels, "px");
        p.add_float("block_size_y", "Altura dos blocos", 28, 1, 512, pixels, "px");
        p.add_float("block_drift_x", "Deriva horizontal", 2.2f, -100, 100, pixels, "px");
        p.add_float("block_drift_y", "Deriva vertical", 0.6f, -100, 100, pixels, "px");
        p.add_float("chromatic_offset", "Separação de cores", 2, 0, 60, pixels, "px");
        p.add_float("noise_intensity", "Intensidade do ruído", 0, 0, 100, percent, "%");
        p.add_int("noise_length", "Duração do ruído inicial", 5, 0, kMaxTrailFrames, frames);
        p.add_bool("pre_trail_noise", "Injetar ruído no rastro", true);
        p.add_bool("motion_only_noise", "Ruído só no movimento", true);
        p.add_bool("blend_with_source", "Preservar áreas paradas", true);
        p.add_float("motion_threshold", "Limiar de movimento", 4, 0, 100, percent, "%");
        p.add_float("motion_feather", "Suavidade da máscara", 12, 0, 100, percent, "%");
        p.add_bool("mask_preview", "Visualizar máscara de movimento", false);
        p.add_float("mix", "Mistura", 100, 0, 100, percent, "%");
        p.add_section_range("pixel_galatic_trails", "Rastro", kTrailFrames, kChromaticOffset);
        p.add_section_range("pixel_galatic_noise", "Ruído", kNoiseIntensity, kMotionOnlyNoise, kInvalidIndex, false);
        p.add_section_range("pixel_galatic_mask", "Máscara de movimento", kBlendWithSource, kMaskPreview, kInvalidIndex, false);
        p.set_tip(kNoiseLength, "O ruído é emitido no começo da camada. Quando injetado no rastro, permanece na memória visual.");
    }

    std::span<const EffectPreset> presets() const noexcept override {
        static constexpr EffectPresetValue kSoft[] = {
            {kTrailFrames, 12}, {kTrailFade, 52}, {kBufferSize, 52}, {kUniformBlocks, 1}, {kBlockX, 12},
            {kBlockY, 12}, {kDriftX, 1.6f}, {kDriftY, .7f}, {kChromaticOffset, .5f},
            {kNoiseIntensity, 0}, {kNoiseLength, 5}, {kPreTrailNoise, 1},
        };
        static constexpr EffectPresetValue kBlocks[] = {
            {kTrailFrames, 32}, {kTrailFade, 19}, {kBufferSize, 20}, {kUniformBlocks, 0}, {kBlockX, 58},
            {kBlockY, 24}, {kDriftX, 3.8f}, {kDriftY, -.3f}, {kChromaticOffset, 4},
            {kNoiseIntensity, 0}, {kNoiseLength, 5}, {kPreTrailNoise, 1},
        };
        static constexpr EffectPresetValue kStreaks[] = {
            {kTrailFrames, 24}, {kTrailFade, 28}, {kBufferSize, 39}, {kUniformBlocks, 0}, {kBlockX, 6},
            {kBlockY, 68}, {kDriftX, .2f}, {kDriftY, 4.6f}, {kChromaticOffset, 3},
            {kNoiseIntensity, 0}, {kNoiseLength, 5}, {kPreTrailNoise, 1},
        };
        static constexpr EffectPresetValue kGrain[] = {
            {kTrailFrames, 22}, {kTrailFade, 34}, {kBufferSize, 25}, {kUniformBlocks, 1}, {kBlockX, 18},
            {kBlockY, 18}, {kDriftX, 2.9f}, {kDriftY, .8f}, {kChromaticOffset, 2.5f},
            {kNoiseIntensity, 38}, {kNoiseLength, 14}, {kPreTrailNoise, 1},
        };
        static const EffectPreset kPresets[] = {
            {"pixel_galatic_soft", "Rastro suave", kSoft},
            {"pixel_galatic_blocks", "Memória em blocos", kBlocks},
            {"pixel_galatic_streaks", "Faixas verticais", kStreaks},
            {"pixel_galatic_grain", "Eco granular", kGrain},
        };
        return kPresets;
    }

    bool demo_values(EffectInstance&, std::vector<ParamValue>& values) const noexcept override {
        if (values.size() < kCount) return false;
        values[kBufferSize] = ParamValue::scalar(10);
        values[kNoiseIntensity] = ParamValue::scalar(35);
        values[kNoiseLength] = ParamValue::scalar(kMaxTrailFrames);
        values[kMotionOnlyNoise] = ParamValue::boolean(false);
        return true;
    }

    bool wants_neighbors() const noexcept override { return true; }
    bool needs_full_input() const noexcept override { return true; }

    void resolve_resources(EffectEval& e) const noexcept override {
        if (e.layer) e.auxTimeFrames = e.time_frames() - static_cast<f64>(e.layer->offset.value);
    }

    bool is_identity(const EffectEval& e) const noexcept override {
        if (e.b(kMaskPreview)) return false;
        return e.f(kMix) <= 0.01f || (e.f(kTrailFade) >= 100.f && e.f(kNoiseIntensity) <= 0.f);
    }

    u32 temporal_neighbors(const EffectEval& e, i32* offsets) const noexcept override {
        if (is_identity(e)) return 0;
        const i32 span = trail_frames(e);
        const i32 ages[kTrailSamples]{1, (span + 3) / 6, (span + 1) / 2, span};
        i32 last = 0;
        u32 count = 0;
        for (const i32 age : ages) {
            if (age <= last) continue;
            offsets[count++] = -age;
            last = age;
        }
        return count;
    }

    void pipelines(std::vector<PipelineKey>& out, SurfaceFormat work) const override {
        out.push_back(PipelineKey::fullscreen(ShaderId::effects_pixel_galatic_trails_frag, work));
        out.push_back(PipelineKey::fullscreen(ShaderId::effects_pixel_galatic_composite_frag, work));
    }

    Status build(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& input, f32,
                 LayerImage& out) const override {
        if (!input.valid() || input.region.w <= 0 || input.region.h <= 0) return Errc::InvalidArgument;

        i32 offsets[kTrailSamples]{};
        const u32 wanted = temporal_neighbors(e, offsets);
        const bool maskPreview = e.b(kMaskPreview);
        const bool preTrailNoise = e.b(kPreTrailNoise);
        const bool motionOnlyNoise = e.b(kMotionOnlyNoise);
        const f64 visibleTime = std::isfinite(e.auxTimeFrames) ? e.auxTimeFrames : e.time_frames();
        const f32 frame = static_cast<f32>(std::floor(visibleTime));
        const f32 noiseLength = bounded(e.f(kNoiseLength), 0, kMaxTrailFrames, 5);
        const f32 noise = bounded(e.f(kNoiseIntensity), 0, 100, 0) * .01f;
        const auto grain_at = [frame, noiseLength, noise](i32 age) {
            const f32 addressedFrame = frame - static_cast<f32>(age);
            return addressedFrame >= 0 && addressedFrame < noiseLength ? noise : 0.f;
        };
        const auto grain_seed = [frame](i32 age) {
            return std::max(0.f, std::fmod(frame - static_cast<f32>(age), 4096.f));
        };

        struct TrailUniforms {
            Vec4 uvMap[kTrailSamples];
            Vec4 sample[kTrailSamples]; // age, coverage, noise, seed
            Vec4 work;                  // buffer dimensions, reciprocal layer size
            Vec4 blocks;                // block size and drift, normalized to the layer
            Vec4 mask;                  // threshold, feather, protect still, preview mask
            Vec4 grain;                 // current noise, seed, motion only, pre-trail
            Vec4 misc;                  // chromatic offset, sample count
        } uniforms{};
        std::array<PassTexture, kTrailSamples + 1> textures;
        textures.fill(PassTexture{input.texture, {}, CommonSampler::LinearClamp});
        const f32 persistence = 1.f - bounded(e.f(kTrailFade), 0, 100, 27) * .01f;
        const f32 span = static_cast<f32>(trail_frames(e));
        u32 count = 0;
        // The most recent contribution is composited last. Missing samples at
        // a cut are dropped instead of replacing them with the current image.
        for (u32 i = wanted; i > 0; --i) {
            const i32 offset = offsets[i - 1];
            for (const auto& neighbor : ctx.neighbors()) {
                if (neighbor.offset != offset || !neighbor.image.valid()) continue;
                const i32 age = -offset;
                const f32 relativeAge = static_cast<f32>(age) / span;
                const f32 coverage = persistence * (0.9f - 0.56f * relativeAge);
                const f32 grain = preTrailNoise ? grain_at(age) : 0.f;
                uniforms.uvMap[count] = EffectBuildContext::uv_map(input.region, neighbor.image.region);
                uniforms.sample[count] = Vec4{static_cast<f32>(age), coverage, grain, grain_seed(age)};
                textures[++count] = PassTexture{neighbor.image.texture, {}, CommonSampler::LinearClamp};
                break;
            }
        }
        const f32 currentNoise = grain_at(0);
        if (!maskPreview && count == 0 && (currentNoise <= 0.f || motionOnlyNoise)) {
            out = input;
            return OkStatus;
        }

        const f32 edge = static_cast<f32>(std::min(kBufferEdge, ctx.max_texture_size()));
        const f32 longest = std::max(input.region.w, input.region.h);
        const f32 scale = std::min(bounded(e.f(kBufferSize), 5, 100, 30) * .01f, edge / longest);
        const u32 width = std::max(1u, static_cast<u32>(std::round(input.region.w * scale)));
        const u32 height = std::max(1u, static_cast<u32>(std::round(input.region.h * scale)));
        const f32 dx = 1.f / input.region.w;
        const f32 dy = 1.f / input.region.h;
        const f32 blockX = bounded(e.f(kBlockX), 1, 512, 28);
        const f32 blockY = e.b(kUniformBlocks) ? blockX : bounded(e.f(kBlockY), 1, 512, 28);
        uniforms.work = Vec4{static_cast<f32>(width), static_cast<f32>(height), dx, dy};
        uniforms.blocks = Vec4{
            std::max(blockX * dx, 1.f / width), std::max(blockY * dy, 1.f / height),
            bounded(e.f(kDriftX), -100, 100, 2.2f) * dx,
            bounded(e.f(kDriftY), -100, 100, 0.6f) * dy,
        };
        uniforms.mask = Vec4{
            bounded(e.f(kMotionThreshold), 0, 100, 4) * .01f,
            std::max(1.f / 255.f, bounded(e.f(kMotionFeather), 0, 100, 12) * .01f),
            e.b(kBlendWithSource) ? 1.f : 0.f, maskPreview ? 1.f : 0.f,
        };
        uniforms.grain = Vec4{currentNoise, grain_seed(0), motionOnlyNoise ? 1.f : 0.f, preTrailNoise ? 1.f : 0.f};
        uniforms.misc = Vec4{bounded(e.f(kChromaticOffset), 0, 60, 2), static_cast<f32>(count), 0, 0};

        const FGTexture trail = ctx.texture("pixel-galatic-trails", width, height);
        if (ctx.fullscreen_pass("pixel-galatic-trails", PassStage::Effects, trail,
                ShaderId::effects_pixel_galatic_trails_frag, textures.data(),
                static_cast<u32>(textures.size()), &uniforms, sizeof(uniforms)) == kInvalidIndex) {
            return Errc::PipelineCompileFailed;
        }

        const Vec4 composite{bounded(e.f(kMix), 0, 100, 100) * .01f, maskPreview ? 1.f : 0.f, 0, 0};
        out = input;
        out.texture = ctx.texture("pixel-galatic-composite", input.width, input.height);
        if (ctx.fullscreen_pass("pixel-galatic-composite", PassStage::Effects, out.texture,
                ShaderId::effects_pixel_galatic_composite_frag,
                {PassTexture{input.texture, {}, CommonSampler::NearestClamp},
                 PassTexture{trail, {}, CommonSampler::NearestClamp}},
                &composite, sizeof(composite)) == kInvalidIndex) {
            return Errc::PipelineCompileFailed;
        }
        return OkStatus;
    }

private:
    static i32 trail_frames(const EffectEval& e) noexcept {
        return static_cast<i32>(std::lround(bounded(e.f(kTrailFrames), 2, kMaxTrailFrames, 18)));
    }
};

} // namespace

void register_pixel_galatic_effect(EffectRegistry& registry) {
    (void)registry.add(std::make_unique<PixelGalatic>());
}

} // namespace aurea::builtin
