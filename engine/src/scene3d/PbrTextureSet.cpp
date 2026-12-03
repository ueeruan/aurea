#include "aurea/scene3d/PbrTextureSet.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <new>

namespace aurea::scene3d {
namespace {

constexpr f32 kByte = 1.0f / 255.0f;

f32 finite_clamp(f32 value, f32 fallback, f32 lo = 0.0f, f32 hi = 1.0f) noexcept {
    return std::isfinite(value) ? std::clamp(value, lo, hi) : fallback;
}

u8 linear_byte(f32 value) noexcept {
    return static_cast<u8>(std::clamp(value, 0.0f, 1.0f) * 255.0f + 0.5f);
}

const std::array<f32, 256> kSrgbDecode = [] {
    std::array<f32, 256> table{};
    for (usize i = 0; i < table.size(); ++i) table[i] = Color::srgb_to_linear(static_cast<f32>(i) * kByte);
    return table;
}();

u8 srgb_byte(f32 value) noexcept {
    // Quantize through the same sRGB transfer as the renderer. The table avoids
    // a power per output channel when material resolution is high.
    static const auto table = [] {
        std::array<u8, 8193> result{};
        for (usize i = 0; i < result.size(); ++i)
            result[i] = linear_byte(Color::linear_to_srgb(static_cast<f32>(i) / 8192.0f));
        return result;
    }();
    return table[static_cast<usize>(std::clamp(value, 0.0f, 1.0f) * 8192.0f + 0.5f)];
}

f32 wrap_uv(f32 position, Wrap mode) noexcept {
    if (mode == Wrap::Clamp) return std::clamp(position, 0.0f, 1.0f);
    if (mode == Wrap::Mirror) {
        const f32 tile = position - 2.0f * std::floor(position * 0.5f);
        return tile <= 1.0f ? tile : 2.0f - tile;
    }
    return position - std::floor(position);
}

u32 wrap_pixel(i32 pixel, u32 size, Wrap mode) noexcept {
    if (pixel < 0) return mode == Wrap::Repeat ? size - 1 : 0;
    if (static_cast<u32>(pixel) >= size) return mode == Wrap::Repeat ? 0 : size - 1;
    return static_cast<u32>(pixel);
}

struct TextureSamples {
    const u8* topLeft;
    const u8* topRight;
    const u8* bottomLeft;
    const u8* bottomRight;
    f32 x, y;

    template<class Read>
    auto interpolate(Read read) const noexcept {
        const auto top = read(topLeft);
        const auto bottom = read(bottomLeft);
        const auto row0 = top + (read(topRight) - top) * x;
        const auto row1 = bottom + (read(bottomRight) - bottom) * x;
        return row0 + (row1 - row0) * y;
    }

    f32 linear(u32 component) const noexcept {
        return interpolate([component](const u8* rgba) { return rgba[component] * kByte; });
    }
};

struct PreparedMap {
    const u8* pixels = nullptr;
    u32 width = 0, height = 0;
    Vec2 scale{1.0f, 1.0f};
    Vec2 offset{};
    f32 cosine = 1.0f, sine = 0.0f;
    Wrap wrapS = Wrap::Repeat, wrapT = Wrap::Repeat;
    PbrTextureChannel channel = PbrTextureChannel::Red;

    explicit operator bool() const noexcept { return pixels != nullptr; }

    Vec2 map_uv(Vec2 uv) const noexcept {
        const f32 u = uv.x * scale.x, v = uv.y * scale.y;
        return {cosine * u + sine * v + offset.x, -sine * u + cosine * v + offset.y};
    }

    TextureSamples sample_map(Vec2 uv) const noexcept {
        const f32 x = wrap_uv(uv.x, wrapS) * static_cast<f32>(width) - 0.5f;
        const f32 y = wrap_uv(uv.y, wrapT) * static_cast<f32>(height) - 0.5f;
        const auto x0 = static_cast<i32>(std::floor(x)), y0 = static_cast<i32>(std::floor(y));
        const usize left = static_cast<usize>(wrap_pixel(x0, width, wrapS)) * 4;
        const usize right = static_cast<usize>(wrap_pixel(x0 + 1, width, wrapS)) * 4;
        const usize top = static_cast<usize>(wrap_pixel(y0, height, wrapT)) * width * 4;
        const usize bottom = static_cast<usize>(wrap_pixel(y0 + 1, height, wrapT)) * width * 4;
        return {pixels + top + left, pixels + top + right, pixels + bottom + left, pixels + bottom + right,
                x - static_cast<f32>(x0), y - static_cast<f32>(y0)};
    }

    TextureSamples sample(Vec2 uv) const noexcept { return sample_map(map_uv(uv)); }

    f32 scalar_map(Vec2 uv) const noexcept {
        const TextureSamples values = sample_map(uv);
        const auto component = static_cast<u32>(channel);
        if (component < 4) return values.linear(component);
        return values.interpolate([](const u8* rgba) {
            return (0.2126f * rgba[0] + 0.7152f * rgba[1] + 0.0722f * rgba[2]) * kByte;
        });
    }

    f32 scalar(Vec2 uv) const noexcept { return scalar_map(map_uv(uv)); }

    f32 valley(Vec2 uv) const noexcept {
        // Four-neighbor Laplacian in texture space. Sampling a one-texel ring
        // keeps the same footprint when a source is tiled, rotated or mirrored.
        const Vec2 center = map_uv(uv);
        const Vec2 dx{1.0f / static_cast<f32>(width), 0.0f};
        const Vec2 dy{0.0f, 1.0f / static_cast<f32>(height)};
        const f32 neighbors = 0.25f * (scalar_map(center - dx) + scalar_map(center + dx) +
                                        scalar_map(center - dy) + scalar_map(center + dy));
        return std::clamp(2.0f * (neighbors - scalar_map(center)), 0.0f, 1.0f);
    }

    Vec2 relief_slope(Vec2 uv) const noexcept {
        const Vec2 center = map_uv(uv);
        const Vec2 dx{1.0f / static_cast<f32>(width), 0.0f};
        const Vec2 dy{0.0f, 1.0f / static_cast<f32>(height)};
        // Bounded gain preserves relief at common map sizes and limits abrupt
        // height changes to a stable tangent-space normal.
        const f32 gainX = 0.5f * static_cast<f32>(std::min(width, 128u));
        const f32 gainY = 0.5f * static_cast<f32>(std::min(height, 128u));
        return {std::clamp((scalar_map(center + dx) - scalar_map(center - dx)) * gainX, -2.0f, 2.0f),
                std::clamp((scalar_map(center + dy) - scalar_map(center - dy)) * gainY, -2.0f, 2.0f)};
    }
};

struct BakeRaster {
    u32 width = 1, height = 1;
};

bool prepare_map(const PbrTextureMapView& source, PreparedMap& out, BakeRaster& raster) noexcept {
    if (!source.image) return true;
    const Image& image = *source.image;
    const u64 texels = static_cast<u64>(image.width) * image.height;
    const auto& pixels = image.pixels();
    // Float UVs and signed neighboring indices require an exactly addressable raster.
    constexpr u32 maxInputSide = 1u << 23;
    if (image.width > maxInputSide || image.height > maxInputSide || texels == 0 ||
        texels > std::numeric_limits<usize>::max() / 4 || pixels.size() != texels * 4) return false;
    const f32 angle = finite_clamp(source.rotation, 0.0f, -6.2831853f, 6.2831853f);
    out.pixels = pixels.data();
    out.width = image.width;
    out.height = image.height;
    out.scale = {finite_clamp(source.scale.x, 1.0f, -256.0f, 256.0f), finite_clamp(source.scale.y, 1.0f, -256.0f, 256.0f)};
    out.offset = {finite_clamp(source.offset.x, 0.0f, -4096.0f, 4096.0f), finite_clamp(source.offset.y, 0.0f, -4096.0f, 4096.0f)};
    out.cosine = std::cos(angle);
    out.sine = std::sin(angle);
    out.wrapS = source.wrapS;
    out.wrapT = source.wrapT;
    out.channel = source.channel;
    raster.width = std::max(raster.width, image.width);
    raster.height = std::max(raster.height, image.height);
    return true;
}

struct SurfaceSample {
    Vec4 baseColor;
    Vec3 normal;
    Vec3 orm;
    Vec3 emissive;
};

Vec3 unit_normal(Vec3 v) noexcept {
    if (v.dot(v) < 1e-8f) return {0.0f, 0.0f, 1.0f};
    return v.normalized();
}

struct PreparedSet {
    PreparedMap baseColor, normal, orm, occlusion, roughness, metallic, emissive, height;
    Vec4 baseColorFactor;
    Vec3 emissiveFactor, emissiveColor;
    f32 roughnessFactor, metallicFactor, metallicFallback, occlusionStrength, normalX, normalY;

    bool prepare(const PbrTextureSetView& source, BakeRaster& raster, bool heightMask) noexcept {
        baseColorFactor = {finite_clamp(source.baseColorFactor.x, 1.0f), finite_clamp(source.baseColorFactor.y, 1.0f),
                           finite_clamp(source.baseColorFactor.z, 1.0f), finite_clamp(source.baseColorFactor.w, 1.0f)};
        emissiveFactor = {finite_clamp(source.emissiveFactor.x, 1.0f), finite_clamp(source.emissiveFactor.y, 1.0f),
                          finite_clamp(source.emissiveFactor.z, 1.0f)};
        emissiveColor = {finite_clamp(source.emissiveColor.x, 0.0f), finite_clamp(source.emissiveColor.y, 0.0f),
                         finite_clamp(source.emissiveColor.z, 0.0f)};
        roughnessFactor = finite_clamp(source.roughnessFactor, 1.0f);
        metallicFactor = finite_clamp(source.metallicFactor, 1.0f);
        metallicFallback = finite_clamp(source.metallicFallback, 0.0f);
        occlusionStrength = finite_clamp(source.occlusionStrength, 1.0f);
        normalX = finite_clamp(source.normalStrength, 1.0f, 0.0f, 4.0f);
        normalY = source.invertNormalY ? -normalX : normalX;
        BakeRaster unusedHeightRaster;
        BakeRaster& heightRaster = heightMask || !source.normal.image ? raster : unusedHeightRaster;
        return prepare_map(source.baseColor, baseColor, raster) && prepare_map(source.normal, normal, raster) &&
               prepare_map(source.orm, orm, raster) && prepare_map(source.occlusion, occlusion, raster) &&
               prepare_map(source.roughness, roughness, raster) && prepare_map(source.metallic, metallic, raster) &&
               prepare_map(source.emissive, emissive, raster) && prepare_map(source.height, height, heightRaster);
    }

    bool has_emission() const noexcept {
        return emissive || emissiveColor.dot(emissiveColor) > 0.0f;
    }

    SurfaceSample sample(Vec2 uv) const noexcept {
        SurfaceSample result{baseColorFactor, {0.0f, 0.0f, 1.0f}, {1.0f, 1.0f, metallicFallback}, emissiveColor};
        if (baseColor) {
            const Vec4 premul = baseColor.sample(uv).interpolate([](const u8* rgba) {
                const f32 alpha = rgba[3] * kByte;
                return Vec4{kSrgbDecode[rgba[0]] * alpha, kSrgbDecode[rgba[1]] * alpha, kSrgbDecode[rgba[2]] * alpha, alpha};
            });
            if (premul.w > 0.0f) result.baseColor = baseColorFactor * Vec4{
                premul.x / premul.w, premul.y / premul.w, premul.z / premul.w, premul.w};
            else result.baseColor = Vec4{};
        }
        if (normal) {
            const Vec3 direction = normal.sample(uv).interpolate([](const u8* rgba) {
                return Vec3{rgba[0] * (2.0f * kByte) - 1.0f, rgba[1] * (2.0f * kByte) - 1.0f,
                            rgba[2] * (2.0f * kByte) - 1.0f};
            });
            result.normal = unit_normal({direction.x * normalX, direction.y * normalY, direction.z});
        } else if (height) {
            const Vec2 slope = height.relief_slope(uv) * normalX;
            result.normal = unit_normal({-slope.x, -slope.y, 1.0f});
        }
        if (orm) result.orm = orm.sample(uv).interpolate([](const u8* rgba) {
            return Vec3{rgba[0] * kByte, rgba[1] * kByte, rgba[2] * kByte};
        });
        if (occlusion) result.orm.x = occlusion.scalar(uv);
        if (roughness) result.orm.y = roughness.scalar(uv);
        if (metallic) result.orm.z = metallic.scalar(uv);
        result.orm.x = 1.0f + (result.orm.x - 1.0f) * occlusionStrength;
        result.orm.y *= roughnessFactor;
        result.orm.z *= metallicFactor;
        if (emissive) {
            const auto color = emissive.sample(uv).interpolate([](const u8* rgba) {
                return Vec3{kSrgbDecode[rgba[0]], kSrgbDecode[rgba[1]], kSrgbDecode[rgba[2]]};
            });
            result.emissive = {color.x * emissiveFactor.x, color.y * emissiveFactor.y, color.z * emissiveFactor.z};
        }
        return result;
    }
};

f32 hash_cell(u32 x, u32 y, u32 seed) noexcept {
    u32 bits = (x * 0x9e3779b9u) ^ (y * 0x85ebca6bu) ^ seed;
    bits ^= bits >> 16;
    bits *= 0x7feb352du;
    bits ^= bits >> 15;
    bits *= 0x846ca68bu;
    bits ^= bits >> 16;
    return static_cast<f32>(bits >> 8) / 16777215.0f;
}

f32 tile_noise(Vec2 uv, u32 period, u32 seed) noexcept {
    const Vec2 p = uv * static_cast<f32>(period);
    const auto x = static_cast<u32>(p.x), y = static_cast<u32>(p.y);
    const u32 nextX = (x + 1) % period, nextY = (y + 1) % period;
    const f32 fx = p.x - static_cast<f32>(x), fy = p.y - static_cast<f32>(y);
    const f32 tx = fx * fx * (3.0f - 2.0f * fx), ty = fy * fy * (3.0f - 2.0f * fy);
    const f32 top = lerpf(hash_cell(x, y, seed), hash_cell(nextX, y, seed), tx);
    const f32 bottom = lerpf(hash_cell(x, nextY, seed), hash_cell(nextX, nextY, seed), tx);
    return lerpf(top, bottom, ty);
}

struct PreparedBlend {
    PbrTextureMaskMode mode;
    PreparedMap mask;
    f32 strength, threshold, softness;
    u32 noiseScale, seed;
    bool invert;

    f32 weight(Vec2 uv, const PreparedSet& base, const PreparedSet& overlay) const noexcept {
        if (mode == PbrTextureMaskMode::Uniform) return strength;
        f32 value = 0.0f;
        switch (mode) {
            case PbrTextureMaskMode::Uniform: break;
            case PbrTextureMaskMode::Image: value = mask.scalar(uv); break;
            case PbrTextureMaskMode::Noise:
                value = 0.7f * tile_noise(uv, noiseScale, seed) +
                        0.3f * tile_noise(uv, noiseScale * 2, seed ^ 0x22b2ae35u);
                break;
            case PbrTextureMaskMode::Height: {
                const f32 valley = base.height ? 1.0f - base.height.scalar(uv) : 0.0f;
                value = overlay.height ? overlay.height.scalar(uv) : valley;
                if (base.height && overlay.height) value = 0.5f * (value + valley);
                break;
            }
            case PbrTextureMaskMode::Curvature:
                value = (base.height ? base.height : overlay.height).valley(uv);
                break;
        }
        const f32 shaped = softness > 0.0f ? std::clamp((value - threshold) / softness + 0.5f, 0.0f, 1.0f)
                                          : (value >= threshold ? 1.0f : 0.0f);
        return strength * (invert ? 1.0f - shaped : shaped);
    }
};

SurfaceSample blend_samples(const SurfaceSample& base, const SurfaceSample& overlay, f32 weight) noexcept {
    const Vec4 a = base.baseColor, b = overlay.baseColor;
    const Vec4 straight = a + (b - a) * weight;
    Vec4 color = straight;
    if (straight.w > 0.0f) {
        const Vec4 premul = a * ((1.0f - weight) * a.w) + b * (weight * b.w);
        color = {premul.x / straight.w, premul.y / straight.w, premul.z / straight.w, straight.w};
    }
    return {color, unit_normal(base.normal + (overlay.normal - base.normal) * weight),
            base.orm + (overlay.orm - base.orm) * weight, base.emissive + (overlay.emissive - base.emissive) * weight};
}

void bound_raster(BakeRaster& raster, u32 sideLimit, u64 maxTexels) noexcept {
    const f64 sideScale = static_cast<f64>(sideLimit) / std::max(raster.width, raster.height);
    const f64 budgetScale = std::sqrt(static_cast<f64>(maxTexels) / (static_cast<f64>(raster.width) * raster.height));
    const f64 scale = std::min({1.0, sideScale, budgetScale});
    raster.width = std::max(1u, static_cast<u32>(raster.width * scale));
    raster.height = std::max(1u, static_cast<u32>(raster.height * scale));
    // For very narrow maps the one-pixel floor may exceed the pixel budget.
    if (raster.width >= raster.height) raster.width = static_cast<u32>(std::min<u64>(raster.width, maxTexels / raster.height));
    else raster.height = static_cast<u32>(std::min<u64>(raster.height, maxTexels / raster.width));
}

void allocate_image(Image& image, BakeRaster raster) {
    image.width = raster.width;
    image.height = raster.height;
    image.rgba.resize(static_cast<usize>(raster.width) * raster.height * 4);
}

} // namespace

Status bake_pbr_texture_set(const PbrTextureSetView& base, const PbrTextureSetView* overlay,
    const PbrTextureBlendSettings& settings, const PbrTextureBakeLimits& limits, PbrBakedTextureSet& out) noexcept {
    if (limits.cancel && limits.cancel->load(std::memory_order_relaxed)) return Errc::Cancelled;
    BakeRaster raster;
    PreparedSet a{}, b{};
    PreparedBlend blend{settings.mode, {}, finite_clamp(settings.strength, 1.0f), finite_clamp(settings.threshold, 0.5f),
                        finite_clamp(settings.softness, 1.0f), static_cast<u32>(finite_clamp(settings.noiseScale, 8.0f, 1.0f, 128.0f) + 0.5f),
                        settings.seed, settings.invertMask};
    const bool layered = overlay && blend.strength > 0.0f;
    const bool heightMask = layered && (blend.mode == PbrTextureMaskMode::Height ||
                                        blend.mode == PbrTextureMaskMode::Curvature);
    if (!a.prepare(base, raster, heightMask)) return Errc::CorruptData;
    if (layered) {
        if (!b.prepare(*overlay, raster, heightMask)) return Errc::CorruptData;
        if (blend.mode == PbrTextureMaskMode::Image) {
            if (!prepare_map(settings.mask, blend.mask, raster)) return Errc::CorruptData;
            if (!blend.mask) return Errc::InvalidArgument;
        } else if (heightMask && !a.height && !b.height) {
            return Errc::InvalidArgument;
        } else if (blend.mode == PbrTextureMaskMode::Noise) {
            raster.width = std::max(raster.width, 256u);
            raster.height = std::max(raster.height, 256u);
        }
    }
    const bool hasNormal = a.normal || a.height || (layered && (b.normal || b.height));
    const bool hasEmission = a.has_emission() || (layered && b.has_emission());
    const u64 maxTexels = limits.maxBytes / (4 * (2 + static_cast<u32>(hasNormal) + static_cast<u32>(hasEmission)));
    if (!maxTexels || !limits.maxSide) return Errc::BudgetExceeded;
    bound_raster(raster, std::min(limits.maxSide, 4096u), maxTexels);

    try {
        PbrBakedTextureSet baked;
        allocate_image(baked.baseColor, raster);
        allocate_image(baked.orm, raster);
        if (hasNormal) allocate_image(baked.normal, raster);
        if (hasEmission) allocate_image(baked.emissive, raster);
        const Vec2 pixel{1.0f / static_cast<f32>(raster.width), 1.0f / static_cast<f32>(raster.height)};
        for (u32 y = 0; y < raster.height; ++y) {
            if (limits.cancel && limits.cancel->load(std::memory_order_relaxed)) return Errc::Cancelled;
            usize offset = static_cast<usize>(y) * raster.width * 4;
            for (u32 x = 0; x < raster.width; ++x, offset += 4) {
                const Vec2 uv{(static_cast<f32>(x) + 0.5f) * pixel.x, (static_cast<f32>(y) + 0.5f) * pixel.y};
                const f32 weight = layered ? blend.weight(uv, a, b) : 0.0f;
                const SurfaceSample sample = weight <= 0.0f ? a.sample(uv) :
                    weight >= 1.0f ? b.sample(uv) : blend_samples(a.sample(uv), b.sample(uv), weight);
                const Vec4 c = sample.baseColor;
                u8* color = baked.baseColor.rgba.data() + offset;
                color[0] = srgb_byte(c.x); color[1] = srgb_byte(c.y); color[2] = srgb_byte(c.z); color[3] = linear_byte(c.w);
                baked.baseColor.hasAlpha |= color[3] < 255;
                const Vec3 packed = sample.orm;
                u8* orm = baked.orm.rgba.data() + offset;
                orm[0] = linear_byte(packed.x); orm[1] = linear_byte(packed.y); orm[2] = linear_byte(packed.z); orm[3] = 255;
                if (hasNormal) {
                    const Vec3 n = sample.normal * 0.5f + Vec3{0.5f, 0.5f, 0.5f};
                    u8* normal = baked.normal.rgba.data() + offset;
                    normal[0] = linear_byte(n.x); normal[1] = linear_byte(n.y); normal[2] = linear_byte(n.z); normal[3] = 255;
                }
                if (hasEmission) {
                    const Vec3 e = sample.emissive;
                    u8* emissive = baked.emissive.rgba.data() + offset;
                    emissive[0] = srgb_byte(e.x); emissive[1] = srgb_byte(e.y); emissive[2] = srgb_byte(e.z); emissive[3] = 255;
                }
            }
        }
        if (limits.cancel && limits.cancel->load(std::memory_order_relaxed)) return Errc::Cancelled;
        out = std::move(baked);
        return OkStatus;
    } catch (const std::bad_alloc&) {
        return Errc::OutOfMemory;
    }
}

} // namespace aurea::scene3d
