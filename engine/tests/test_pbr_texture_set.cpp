#include "TestFramework.hpp"
#include "aurea/scene3d/PbrTextureSet.hpp"

#include <algorithm>
#include <limits>

using namespace aurea;
using namespace aurea::scene3d;

namespace {

Image image(u32 width, u32 height, std::initializer_list<u8> rgba) {
    Image result;
    result.width = width;
    result.height = height;
    result.rgba = rgba;
    return result;
}

} // namespace

AUREA_TEST(PbrTextureSet, BlendsSrgbInLinearLightAndKeepsPremultipliedColor) {
    const Image black = image(1, 1, {0, 0, 0, 255});
    const Image white = image(1, 1, {255, 255, 255, 255});
    const Image transparentRed = image(1, 1, {255, 0, 0, 0});
    PbrTextureSetView base, overlay;
    base.baseColor.image = &black;
    overlay.baseColor.image = &white;
    PbrTextureBlendSettings mix;
    mix.strength = 0.5f;
    PbrBakedTextureSet baked;
    AUREA_CHECK(bake_pbr_texture_set(base, &overlay, mix, {}, baked).ok());
    AUREA_CHECK(baked.baseColor.rgba == (std::vector<u8>{188, 188, 188, 255}));
    AUREA_CHECK(baked.normal.rgba.empty() && baked.emissive.rgba.empty());

    overlay.baseColor.image = &transparentRed;
    AUREA_CHECK(bake_pbr_texture_set(base, &overlay, mix, {}, baked).ok());
    AUREA_CHECK(baked.baseColor.rgba == (std::vector<u8>{0, 0, 0, 128}));
    AUREA_CHECK(baked.baseColor.hasAlpha);
}

AUREA_TEST(PbrTextureSet, SeparatesOrmInputsAndNormalizesTangentNormals) {
    const Image packed = image(1, 1, {64, 120, 240, 255});
    const Image normal = image(1, 1, {128, 218, 218, 255});
    const Image rough = image(1, 1, {0, 0, 180, 255});
    const Image emission = image(1, 1, {60, 128, 240, 255});
    PbrTextureSetView base;
    base.orm.image = &packed;
    base.roughness.image = &rough;
    base.roughness.channel = PbrTextureChannel::Blue;
    base.normal.image = &normal;
    base.emissive.image = &emission;
    base.invertNormalY = true;
    base.occlusionStrength = 0.5f;
    base.metallicFactor = 0.5f;
    PbrTextureSetView overlay;
    overlay.metallicFallback = 0.8f;
    PbrTextureBlendSettings mix;
    mix.strength = 0.5f;
    PbrBakedTextureSet baked;
    AUREA_CHECK(bake_pbr_texture_set(base, nullptr, mix, {}, baked).ok());
    AUREA_CHECK(baked.orm.rgba == (std::vector<u8>{160, 180, 120, 255}));
    AUREA_CHECK(baked.emissive.rgba == emission.rgba);
    AUREA_CHECK_EQ(baked.normal.rgba.size(), usize{4});
    if (baked.normal.rgba.size() == 4) AUREA_CHECK_NEAR(baked.normal.rgba[1], 37, 1);

    AUREA_CHECK(bake_pbr_texture_set(base, &overlay, mix, {}, baked).ok());
    AUREA_CHECK(baked.orm.rgba == (std::vector<u8>{207, 218, 162, 255}));
    AUREA_CHECK_EQ(baked.normal.rgba.size(), usize{4});
    if (baked.normal.rgba.size() != 4) return;
    const Vec3 decoded{baked.normal.rgba[0] / 127.5f - 1.0f, baked.normal.rgba[1] / 127.5f - 1.0f,
                       baked.normal.rgba[2] / 127.5f - 1.0f};
    AUREA_CHECK_NEAR(decoded.length(), 1.0f, 0.01f);
    AUREA_CHECK_NEAR(decoded.y, -0.383f, 0.01f);
}

AUREA_TEST(PbrTextureSet, ImageAndHeightMasksRespectOpacityAndValleys) {
    const Image mask = image(2, 1, {0, 255, 255, 0, 255, 0, 0, 255});
    PbrTextureSetView base, overlay;
    base.baseColorFactor = {0.0f, 0.0f, 0.0f, 1.0f};
    base.height.image = &mask;
    base.height.channel = PbrTextureChannel::Alpha;
    PbrTextureBlendSettings mix;
    mix.mode = PbrTextureMaskMode::Image;
    mix.mask = base.height;
    mix.strength = 0.5f;
    PbrBakedTextureSet baked;
    AUREA_CHECK(bake_pbr_texture_set(base, &overlay, mix, {}, baked).ok());
    AUREA_CHECK(baked.baseColor.rgba == (std::vector<u8>{0, 0, 0, 255, 188, 188, 188, 255}));
    mix.invertMask = true;
    AUREA_CHECK(bake_pbr_texture_set(base, &overlay, mix, {}, baked).ok());
    const auto inverted = baked.baseColor.rgba;
    AUREA_CHECK(inverted == (std::vector<u8>{188, 188, 188, 255, 0, 0, 0, 255}));

    mix.mode = PbrTextureMaskMode::Height;
    mix.invertMask = false;
    AUREA_CHECK(bake_pbr_texture_set(base, &overlay, mix, {}, baked).ok());
    AUREA_CHECK(baked.baseColor.rgba == inverted);
    base.height.image = nullptr;
    AUREA_CHECK_EQ(bake_pbr_texture_set(base, &overlay, mix, {}, baked).code(), Errc::InvalidArgument);
    AUREA_CHECK(baked.baseColor.rgba == inverted);
}

AUREA_TEST(PbrTextureSet, CurvatureMaskSelectsValleysAndRejectsMissingHeight) {
    const Image valley = image(3, 3, {255, 0, 0, 255, 255, 0, 0, 255, 255, 0, 0, 255,
                                      255, 0, 0, 255,   0, 0, 0, 255, 255, 0, 0, 255,
                                      255, 0, 0, 255, 255, 0, 0, 255, 255, 0, 0, 255});
    PbrTextureSetView base, overlay;
    base.baseColorFactor = {0.0f, 0.0f, 0.0f, 1.0f};
    base.height.image = &valley;
    PbrTextureBlendSettings blend;
    blend.mode = PbrTextureMaskMode::Curvature;
    PbrBakedTextureSet baked;
    AUREA_CHECK(bake_pbr_texture_set(base, &overlay, blend, {}, baked).ok());
    const auto pixels = baked.baseColor.rgba;
    AUREA_CHECK_EQ(pixels.size(), usize{36});
    for (usize i = 0; i < pixels.size(); i += 4) AUREA_CHECK_EQ(pixels[i], i == 16 ? 255u : 0u);
    overlay.height.image = base.height.image;
    base.height.image = nullptr;
    AUREA_CHECK(bake_pbr_texture_set(base, &overlay, blend, {}, baked).ok());
    AUREA_CHECK(baked.baseColor.rgba == pixels);
    blend.invertMask = true;
    AUREA_CHECK(bake_pbr_texture_set(base, &overlay, blend, {}, baked).ok());
    for (usize i = 0; i < baked.baseColor.rgba.size(); i += 4)
        AUREA_CHECK_EQ(baked.baseColor.rgba[i], i == 16 ? 0u : 255u);
    overlay.height.image = nullptr;
    AUREA_CHECK_EQ(bake_pbr_texture_set(base, &overlay, blend, {}, baked).code(), Errc::InvalidArgument);
}

AUREA_TEST(PbrTextureSet, HeightProvidesReliefWhenNoNormalMapIsSupplied) {
    const Image ramp = image(3, 1, {0, 0, 0, 255, 128, 0, 0, 255, 255, 0, 0, 255});
    const Image explicitNormal = image(1, 1, {128, 128, 255, 255});
    PbrTextureSetView set;
    set.height.image = &ramp;
    set.height.wrapS = Wrap::Clamp;
    PbrBakedTextureSet baked;
    AUREA_CHECK(bake_pbr_texture_set(set, nullptr, {}, {}, baked).ok());
    AUREA_CHECK_EQ(baked.normal.rgba.size(), usize{12});
    if (baked.normal.rgba.size() == 12) {
        AUREA_CHECK_NEAR(baked.normal.rgba[4], 21, 1);
        AUREA_CHECK_EQ(baked.normal.rgba[5], 128);
        AUREA_CHECK_NEAR(baked.normal.rgba[6], 198, 1);
    }

    set.normal.image = &explicitNormal;
    AUREA_CHECK(bake_pbr_texture_set(set, nullptr, {}, {}, baked).ok());
    AUREA_CHECK(baked.normal.rgba == explicitNormal.rgba);
    const Image corrupt = image(3, 1, {});
    set.height.image = &corrupt;
    AUREA_CHECK_EQ(bake_pbr_texture_set(set, nullptr, {}, {}, baked).code(), Errc::CorruptData);
    AUREA_CHECK(baked.normal.rgba == explicitNormal.rgba);
}

AUREA_TEST(PbrTextureSet, RepeatsUvAndBoundsSeededNoiseAndMemory) {
    const Image baseImage = image(2, 1, {0, 0, 0, 255, 255, 255, 255, 255});
    const Image wide = image(4, 1, {0, 0, 0, 255, 0, 0, 0, 255, 0, 0, 0, 255, 0, 0, 0, 255});
    PbrTextureSetView tiled;
    tiled.baseColor.image = &baseImage;
    tiled.baseColor.scale.x = 2.0f;
    tiled.orm.image = &wide;
    PbrBakedTextureSet baked;
    AUREA_CHECK(bake_pbr_texture_set(tiled, nullptr, {}, {}, baked).ok());
    AUREA_CHECK(baked.baseColor.rgba == (std::vector<u8>{0, 0, 0, 255, 255, 255, 255, 255,
                                                       0, 0, 0, 255, 255, 255, 255, 255}));

    PbrTextureSetView white;
    PbrTextureBlendSettings mix;
    mix.mode = PbrTextureMaskMode::Noise;
    mix.seed = 12;
    mix.noiseScale = std::numeric_limits<f32>::quiet_NaN();
    PbrTextureBakeLimits limits;
    limits.maxSide = 32;
    limits.maxBytes = 2048;
    AUREA_CHECK(bake_pbr_texture_set(tiled, &white, mix, limits, baked).ok());
    AUREA_CHECK_EQ(baked.baseColor.width, 16u);
    AUREA_CHECK_EQ(baked.baseColor.height, 16u);
    AUREA_CHECK_EQ(baked.baseColor.rgba.size() + baked.orm.rgba.size(), usize{2048});
    const auto original = baked.baseColor.rgba;
    AUREA_CHECK(bake_pbr_texture_set(tiled, &white, mix, limits, baked).ok());
    AUREA_CHECK(baked.baseColor.rgba == original);
    ++mix.seed;
    AUREA_CHECK(bake_pbr_texture_set(tiled, &white, mix, limits, baked).ok());
    AUREA_CHECK(baked.baseColor.rgba != original);

    const auto last = baked.baseColor.rgba;
    std::atomic<bool> abort{true};
    limits.cancel = &abort;
    AUREA_CHECK_EQ(bake_pbr_texture_set(tiled, &white, mix, limits, baked).code(), Errc::Cancelled);
    abort = false;
    limits.maxBytes = 7;
    AUREA_CHECK_EQ(bake_pbr_texture_set(tiled, &white, mix, limits, baked).code(), Errc::BudgetExceeded);
    AUREA_CHECK(baked.baseColor.rgba == last);
}
