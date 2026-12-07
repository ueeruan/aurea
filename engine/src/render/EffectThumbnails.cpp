#include "EffectThumbnails.hpp"

#include "aurea/effects/Effect.hpp"
#include "aurea/effects/Parameter.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <iterator>

extern "C" unsigned char* stbi_load_from_memory(const unsigned char*, int, int*, int*, int*, int);
extern "C" void stbi_image_free(void*);

namespace aurea {

namespace {

using V = EffectThumbValue;
using S = EffectThumbScene;

// Valores por id de parâmetro. Um id errado é ignorado (e acusado pelo teste
// EffectThumbTuningNamesExist).
constexpr V kLongShadow[]{{"length", {70}}, {"opacity", {70}}};
constexpr V kRoughen[]{{"border", {16}}, {"scale", {18}}};
constexpr V kShadowStudio[]{{"length", {90}}, {"softness", {8}}, {"opacity", {85}}};
constexpr V kBorder[]{{"width", {9}}};
constexpr V kDropShadow[]{{"distance", {20}}, {"softness", {10}}, {"opacity", {90}}};
constexpr V kStroke[]{{"width", {8}}, {"position", {0}}};
constexpr V kChoker[]{{"choke1", {9}}};
constexpr V kRefine[]{{"choke", {4}}, {"feather", {10}}};
constexpr V kRadialShadow[]{{"projection_distance", {22}}, {"light_source", {0.2f, 0.2f}}, {"softness", {3}}, {"opacity", {90}}};
constexpr V kInnerShadow[]{{"distance", {16}}, {"size", {14}}, {"opacity", {100}}};
constexpr V kLightWrap[]{{"width", {26}}, {"intensity", {200}}};
constexpr V kInnerGlow[]{{"radius", {24}}, {"intensity", {140}}};
constexpr V kBevelAlpha[]{{"width", {12}}, {"strength", {180}}};
constexpr V kGreenKey[]{{"threshold", {0.45f}}, {"feather", {0.08f}}};
constexpr V kChromaKey[]{{"tolerance", {34}}};
constexpr V kColorRange[]{{"min_1", {0}}, {"max_1", {70}}, {"min_2", {140}}, {"max_2", {255}}, {"min_3", {0}}, {"max_3", {110}}};
constexpr V kStreaks[]{{"to_distance", {0.45f}}, {"threshold", {35}}, {"gain", {4}}, {"exposure", {3}}};
constexpr V kEdgeMasked[]{{"amount", {16}}, {"edge_strength", {3}}};
constexpr V kMedian[]{{"radius_x", {4}}, {"radius_y", {4}}};
constexpr V kUnsharp[]{{"amount", {400}}, {"radius", {2.5f}}};
constexpr V kSharpen[]{{"amount", {100}}};
constexpr V kHalation[]{{"threshold", {35}}, {"radius", {30}}, {"amount", {400}}};
constexpr V kPixelSort[]{{"threshold_low", {12}}, {"threshold_high", {100}}, {"length", {100}}, {"direction", {1}}};
constexpr V kCornerPin[]{{"tl_x", {8}}, {"tl_y", {22}}, {"tr_x", {92}}, {"tr_y", {4}}, {"br_x", {86}}, {"br_y", {96}}, {"bl_x", {20}}, {"bl_y", {78}}};
constexpr V kTracery[]{{"detect", {1}}, {"threshold", {42}}, {"stroke", {2}}, {"marker_size", {6}}};
constexpr V kAperture[]{{"completion", {55}}, {"feather", {4}}};
constexpr V kVignette[]{{"amount", {100}}, {"size", {30}}};
constexpr V kOffset[]{{"offset", {90, 60}}};
constexpr V kStarglow[]{{"length", {120}}, {"boost", {5}}, {"threshold", {60}}};
constexpr V kGlare[]{{"brightness", {8}}, {"threshold", {0.5f}}, {"threshold_blur", {1}}, {"size", {1.4f}}};
constexpr V kSplit[]{{"split1", {55}}, {"split2", {55}}};
constexpr V kVectorBlur[]{{"amount", {70}}, {"map_softness", {12}}};
constexpr V kDrizzle[]{{"drip_rate", {2}}, {"displacement", {45}}, {"ripple_height", {160}}};
constexpr V kStrobe[]{{"blend", {35}}};
constexpr V kLimiter[]{{"signal_max", {50}}};
constexpr V kBroadcast[]{{"method", {2}}};
constexpr V kColorLuma[]{{"channel", {0}}, {"threshold", {0.45f}}, {"feather", {0.08f}}};
constexpr V kRain[]{{"amount", {1600}}, {"drop_size", {2}}, {"opacity", {90}}};
constexpr V kSnow[]{{"amount", {1500}}, {"flake_size", {5}}};
constexpr V kRipple[]{{"progress", {18}}, {"amplitude", {14}}, {"wavelength", {60}}};
constexpr V kPhotographic[]{{"amount", {12}}};
constexpr V kRepeatRow[]{{"count", {4}}, {"spacing", {61, 0}}};
constexpr V kRepeatLine[]{{"count", {5}}, {"spacing", {41, 38}}, {"end_opacity", {30}}};
constexpr V kRepeatGrid[]{{"count", {9}}, {"columns", {3}}, {"spacing", {80, 82}}};
constexpr V kRepeatRadial[]{{"count", {7}}, {"radius", {82}}};
constexpr V kRepeatScatter[]{{"count", {9}}, {"spacing", {170, 170}}};
constexpr V kWire[]{{"point_a", {0.08f, 0.16f}}, {"point_b", {0.94f, 0.62f}}, {"thickness", {12}}};
constexpr V kWiggly[]{{"amount", {160}}, {"rotation", {12}}, {"motion_blur", {100}}};
constexpr V kShatterMid[]{{"progress", {30}}, {"force", {180}}};
constexpr V kExplodeMid[]{{"progress", {20}}, {"pieces", {60}}};

constexpr EffectThumbTuning kTunings[] = {
    // Precisam de um objeto recortado: a foto cobre o quadro e não tem borda.
    {"aurea.stylize.long_shadow", S::Small, false, -1, kLongShadow},
    {"aurea.stylize.roughen_edges", S::Cutout, false, -1, kRoughen},
    {"aurea.light.shadow_studio_3", S::Small, false, -1, kShadowStudio},
    {"aurea.stylize.border", S::Cutout, false, -1, kBorder},
    {"aurea.stylize.drop_shadow", S::Cutout, false, -1, kDropShadow},
    {"aurea.stylize.drop_shadow_reference", S::Cutout, false, -1, kDropShadow},
    {"aurea.stylize.stroke_outline", S::Cutout, false, -1, kStroke},
    {"aurea.key.matte_choker", S::Cutout, true, -1, kChoker},
    {"aurea.key.matte_refine", S::Cutout, true, -1, kRefine},
    {"aurea.stylize.radial_shadow", S::Small, false, -1, kRadialShadow},
    {"aurea.stylize.radial_shadow_reference", S::Small, false, -1, kRadialShadow},
    {"aurea.stylize.inner_shadow", S::Cutout, false, -1, kInnerShadow},
    {"aurea.light.inner_glow", S::Cutout, false, -1, kInnerGlow},
    {"aurea.light.light_wrap", S::Cutout, false, -1, kLightWrap},
    {"aurea.stylize.bevel_alpha", S::Cutout, false, -1, kBevelAlpha},
    {"aurea.color.fill", S::Cutout},
    {"aurea.generate.eyedropper_fill", S::Cutout},
    {"aurea.repeat.basic", S::Left, false, -1, kRepeatRow},
    {"aurea.repeat.linear", S::Corner, false, -1, kRepeatLine},
    {"aurea.repeat.grid", S::Corner, false, -1, kRepeatGrid},
    {"aurea.repeat.radial", S::Tiny, false, -1, kRepeatRadial},
    {"aurea.repeat.scatter", S::Tiny, false, -1, kRepeatScatter},
    {"aurea.repeat.arrange", S::Tiny},
    // Fundo verde.
    {"aurea.key.chroma", S::Green, true, -1, kChromaKey},
    {"aurea.key.chroma_basic", S::Green, true, -1, kGreenKey},
    {"aurea.key.color_range", S::Green, true, -1, kColorRange},
    // A foto ruim, antes | depois.
    {"aurea.blur.median", S::Rough, true, -1, kMedian},
    {"aurea.blur.unsharp", S::Photo, true, -1, kUnsharp},
    {"aurea.blur.sharpen", S::Photo, true, -1, kSharpen},
    {"aurea.blur.edge_masked", S::Rough, true, -1, kEdgeMasked},
    {"aurea.color.video_limiter", S::Lights, true, -1, kLimiter},
    {"aurea.color.broadcast_colors", S::Photo, true, -1, kBroadcast},
    {"aurea.key.simple_wire_removal", S::Wire, true, -1, kWire},
    // Pontos de luz.
    {"aurea.light.exposure_streaks", S::Lights, false, -1, kStreaks},
    {"aurea.light.halation", S::Lights, false, -1, kHalation},
    {"aurea.light.starglow", S::Lights, false, -1, kStarglow},
    {"aurea.light.diffraction_glare", S::Lights, false, -1, kGlare},
    // A mesma foto, com valores que aparecem.
    {"aurea.stylize.pixel_sort", S::Photo, false, -1, kPixelSort},
    {"aurea.3d.explode", S::Photo, false, -1, kExplodeMid},
    {"aurea.3d.shatter", S::Photo, false, -1, kShatterMid},
    {"aurea.distort.corner_pin", S::Photo, false, -1, kCornerPin},
    {"aurea.generate.tracery", S::Photo, false, -1, kTracery},
    {"aurea.transition.circular_aperture", S::Photo, false, -1, kAperture},
    {"aurea.stylize.vignette", S::Photo, false, -1, kVignette},
    {"aurea.transform.offset", S::Photo, false, -1, kOffset},
    {"aurea.distort.split", S::Photo, false, -1, kSplit},
    {"aurea.blur.vector_blur", S::Photo, false, -1, kVectorBlur},
    {"aurea.distort.drizzle", S::Photo, false, -1, kDrizzle},
    {"aurea.stylize.strobe_light", S::Photo, false, 4, kStrobe},
    {"aurea.key.color_luma", S::Green, true, -1, kColorLuma},
    {"aurea.generate.rain", S::Photo, false, -1, kRain},
    {"aurea.generate.snow", S::Photo, false, -1, kSnow},
    {"aurea.distort.ripple_dissolve", S::Photo, false, -1, kRipple},
    {"aurea.blur.photographic", S::Photo, false, -1, kPhotographic},
    {"aurea.distort.shake", S::Photo, false, -1, kWiggly},
};

[[nodiscard]] f32 smooth01(f32 e0, f32 e1, f32 x) noexcept {
    const f32 t = std::clamp((x - e0) / (e1 - e0), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

/// O perfil do vaso (o mesmo de tools/gerar_previa_efeitos.py), 0..1 do quadro.
[[nodiscard]] f32 vase_half_width(f32 v) noexcept {
    if (v < 0.165f || v > 0.80f) return 0.0f;
    const f32 q = (v - 0.585f) / 0.225f;
    const f32 body = 0.245f * std::sqrt(std::max(0.0f, 1.0f - q * q));
    const f32 neck = v < 0.45f ? 0.075f + 0.030f * smooth01(0.25f, 0.17f, v) : 0.0f;
    return std::max(body, neck);
}

/// Cobertura do vaso (0..1) em (u, v), amostrada 3×3 em passos de `px`.
[[nodiscard]] f32 vase_coverage(f32 u, f32 v, f32 px) noexcept {
    int hits = 0;
    for (int j = -1; j <= 1; ++j)
        for (int i = -1; i <= 1; ++i)
            hits += std::fabs(u + static_cast<f32>(i) * px / 3.0f - 0.5f) < vase_half_width(v + static_cast<f32>(j) * px / 3.0f) - 0.003f;
    return static_cast<f32>(hits) / 9.0f;
}

[[nodiscard]] f32 noise01(u32 x, u32 y) noexcept {
    u32 h = x * 374761393u + y * 668265263u;
    h = (h ^ (h >> 13)) * 1274126177u;
    return static_cast<f32>((h ^ (h >> 16)) & 0xffffu) / 65535.0f;
}

struct Sampler {
    const u8* px; u32 w, h;
    void at(f32 u, f32 v, f32 out[3]) const noexcept {
        const f32 x = std::clamp(u * static_cast<f32>(w) - 0.5f, 0.0f, static_cast<f32>(w - 1));
        const f32 y = std::clamp(v * static_cast<f32>(h) - 0.5f, 0.0f, static_cast<f32>(h - 1));
        const u32 x0 = static_cast<u32>(x), y0 = static_cast<u32>(y), x1 = std::min(x0 + 1, w - 1), y1 = std::min(y0 + 1, h - 1);
        const f32 fx = x - static_cast<f32>(x0), fy = y - static_cast<f32>(y0);
        for (u32 c = 0; c < 3; ++c) {
            const auto p = [&](u32 xx, u32 yy) { return static_cast<f32>(px[(static_cast<usize>(yy) * w + xx) * 4 + c]); };
            out[c] = (p(x0, y0) * (1 - fx) + p(x1, y0) * fx) * (1 - fy) + (p(x0, y1) * (1 - fx) + p(x1, y1) * fx) * fy;
        }
    }
};

} // namespace

const EffectThumbTuning* effect_thumb_tuning(std::string_view key) noexcept {
    for (const EffectThumbTuning& t : kTunings) if (key == t.key) return &t;
    return nullptr;
}

u32 effect_thumb_tuning_count() noexcept { return static_cast<u32>(std::size(kTunings)); }

void effect_thumb_apply(const EffectThumbTuning& tuning, const ParameterRegistry& params,
                        std::vector<ParamValue>& values) noexcept {
    for (const EffectThumbValue& v : tuning.values) {
        for (u32 i = 0; i < params.count() && i < values.size(); ++i) {
            if (std::strcmp(params.at(i).id, v.param) != 0) continue;
            for (u32 c = 0; c < 4; ++c) values[i].v[c] = v.v[c];
            break;
        }
    }
}

bool effect_thumb_scene(EffectThumbScene scene, const std::vector<u8>& photo, u32 photoW, u32 photoH, u32 w, u32 h,
                        std::vector<u8>& out) noexcept {
    if (scene == S::Photo || !photoW || !photoH || !w || !h || photo.size() < static_cast<usize>(photoW) * photoH * 4) return false;
    const Sampler src{photo.data(), photoW, photoH};
    out.resize(static_cast<usize>(w) * h * 4);
    // O quadrado central da foto preenche o quadro, como no caminho normal.
    const f32 W = static_cast<f32>(w), H = static_cast<f32>(h), side = std::max(W, H);
    const f32 lights[4][3]{{0.22f, 0.24f, 0.016f}, {0.74f, 0.16f, 0.020f}, {0.45f, 0.50f, 0.022f}, {0.86f, 0.46f, 0.012f}};
    for (u32 y = 0; y < h; ++y) {
        for (u32 x = 0; x < w; ++x) {
            f32 u = 0.5f + (static_cast<f32>(x) + 0.5f - W * 0.5f) / side;
            f32 v = 0.5f + (static_cast<f32>(y) + 0.5f - H * 0.5f) / side;
            f32 px = 1.0f / side, alpha = 1.0f, c[3];
            if (effect_thumb_cutout(scene) && scene != S::Cutout) {
                const f32 k = scene == S::Small ? 0.5f : 0.32f;
                const f32 cx = scene == S::Left ? 0.14f : scene == S::Corner ? 0.18f : 0.5f;
                const f32 cy = scene == S::Corner ? 0.20f : 0.5f;
                u = 0.5f + (u - cx) / k;
                v = 0.4825f + (v - cy) / k;   // 0,4825 = meio da altura do vaso
                px /= k;
            }
            if (scene == S::Rough) {   // ~80 px de lado e ruído de sensor
                constexpr f32 k = 84.0f;
                src.at((std::floor(u * k) + 0.5f) / k, (std::floor(v * k) + 0.5f) / k, c);
                const f32 n = (noise01(x, y) - 0.5f) * 46.0f;
                for (f32& q : c) q += n;
            } else {
                src.at(u, v, c);
            }
            if (effect_thumb_cutout(scene)) {
                alpha = vase_coverage(u, v, px);
            } else if (scene == S::Green) {
                const f32 k = vase_coverage(u, v, px), green[3]{28.0f, 196.0f, 62.0f};
                for (u32 i = 0; i < 3; ++i) c[i] = green[i] + (c[i] - green[i]) * k;
            } else if (scene == S::Wire) {
                const f32 ax = 0.08f, ay = 0.16f, dx = 0.86f, dy = 0.46f;
                const f32 t = std::clamp(((u - ax) * dx + (v - ay) * dy) / (dx * dx + dy * dy), 0.0f, 1.0f);
                const f32 d = std::hypot(u - ax - dx * t, v - ay - dy * t);
                const f32 k = 1.0f - smooth01(0.007f, 0.011f, d);
                for (f32& q : c) q += (225.0f - q) * k;
            } else if (scene == S::Lights) {
                for (f32& q : c) q *= 0.45f;
                for (const auto& l : lights) {
                    const f32 k = 1.0f - smooth01(l[2] * 0.7f, l[2], std::hypot(u - l[0], v - l[1]));
                    const f32 hot[3]{255.0f, 250.0f, 238.0f};
                    for (u32 i = 0; i < 3; ++i) c[i] += (hot[i] - c[i]) * k;
                }
            }
            u8* p = &out[(static_cast<usize>(y) * w + x) * 4];
            for (u32 i = 0; i < 3; ++i) p[i] = static_cast<u8>(std::clamp(c[i], 0.0f, 255.0f) + 0.5f > 255.0f ? 255 : std::clamp(c[i], 0.0f, 255.0f) + 0.5f);
            p[3] = static_cast<u8>(alpha * 255.0f + 0.5f);
        }
    }
    return true;
}

bool effect_thumb_art_rgba(std::string_view key, u32 w, u32 h, std::vector<u8>& out) noexcept {
    const std::span<const u8> jpeg = effect_thumb_art(key);
    if (jpeg.empty() || !w || !h) return false;
    int iw = 0, ih = 0, n = 0;
    u8* px = stbi_load_from_memory(jpeg.data(), static_cast<int>(jpeg.size()), &iw, &ih, &n, 4);
    if (!px) return false;
    const Sampler src{px, static_cast<u32>(iw), static_cast<u32>(ih)};
    out.resize(static_cast<usize>(w) * h * 4);
    const f32 W = static_cast<f32>(w), H = static_cast<f32>(h), side = std::max(W, H);
    for (u32 y = 0; y < h; ++y) {
        for (u32 x = 0; x < w; ++x) {
            f32 c[3];
            src.at(0.5f + (static_cast<f32>(x) + 0.5f - W * 0.5f) / side, 0.5f + (static_cast<f32>(y) + 0.5f - H * 0.5f) / side, c);
            u8* p = &out[(static_cast<usize>(y) * w + x) * 4];
            for (u32 i = 0; i < 3; ++i) p[i] = static_cast<u8>(std::min(255.0f, c[i] + 0.5f));
            p[3] = 255;
        }
    }
    stbi_image_free(px);
    return true;
}

} // namespace aurea
