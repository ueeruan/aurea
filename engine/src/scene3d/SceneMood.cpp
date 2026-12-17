// =============================================================================
//  Aurea / scene3d / SceneMood.cpp
//
//  Ambientes prontos e os cartões do painel Ambiente 3D (SceneMood.hpp).
//
//  O cartão é um traçador mínimo: câmera baixa, bola cromada (mostra o
//  ambiente) e bola fosca (mostra de onde vem a luz) num chão. A luz é o
//  panorama do estúdio (StudioEnvironment) reduzido: o reflexo amostra direto,
//  o difuso sai de 9 harmônicos esféricos, a sombra é a oclusão das esferas na
//  direção da luz dominante.
// =============================================================================
#include "aurea/scene3d/SceneMood.hpp"

#include "aurea/scene3d/StudioEnvironment.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <memory>
#include <mutex>

namespace aurea::scene3d {
namespace {

constexpr SceneMood kMoods[kSceneMoodCount] = {
    // key        estúdio int  giro   exp  chão  cor do chão              rug    refl  cont  fade  molh poça  névoa dens    raios cor                      bloom força  lim    tone
    {"padrao",     0, 1.00f,   0.f, 1.00f, 0, {0.50f, 0.50f, 0.50f}, 0.35f, 0.50f, 0.8f,  6.f, 0.0f, 260.f, false, 0.0010f, 1.0f, {0.50f, 0.50f, 0.55f}, true, 0.60f, 1.25f, 0},
    {"estudio",    5, 1.15f,   0.f, 1.00f, 1, {0.62f, 0.62f, 0.63f}, 0.42f, 0.22f, 0.9f, 10.f, 0.0f, 260.f, false, 0.0010f, 1.0f, {0.50f, 0.50f, 0.55f}, true, 0.45f, 1.25f, 0},
    {"produto",    2, 1.20f,   0.f, 1.05f, 1, {0.86f, 0.86f, 0.87f}, 0.22f, 0.40f, 0.9f, 12.f, 0.0f, 260.f, false, 0.0010f, 1.0f, {0.50f, 0.50f, 0.55f}, true, 0.30f, 1.40f, 0},
    {"sol",        3, 1.00f,  35.f, 1.00f, 1, {0.22f, 0.21f, 0.19f}, 0.70f, 0.00f, 0.9f, 18.f, 0.0f, 260.f, false, 0.0010f, 1.0f, {0.50f, 0.50f, 0.55f}, true, 0.60f, 1.40f, 5},
    {"entardecer", 3, 0.75f, 120.f, 0.90f, 1, {0.36f, 0.20f, 0.10f}, 0.45f, 0.25f, 0.8f, 18.f, 0.0f, 260.f, true,  0.0004f, 2.2f, {0.80f, 0.36f, 0.14f}, true, 1.00f, 1.00f, 3},
    {"noite",      1, 0.80f,   0.f, 0.85f, 1, {0.02f, 0.03f, 0.06f}, 0.18f, 0.60f, 0.8f, 16.f, 0.0f, 260.f, true,  0.0004f, 1.4f, {0.03f, 0.06f, 0.16f}, true, 0.90f, 1.00f, 1},
    {"luxo",       4, 1.10f,   0.f, 1.00f, 1, {0.012f, 0.012f, 0.014f}, 0.06f, 0.90f, 0.8f, 24.f, 0.0f, 260.f, false, 0.0010f, 1.0f, {0.50f, 0.50f, 0.55f}, true, 0.70f, 1.20f, 0},
    {"neon",       1, 1.00f,  60.f, 1.05f, 1, {0.10f, 0.02f, 0.16f}, 0.12f, 0.75f, 0.8f, 20.f, 0.0f, 260.f, true,  0.0005f, 2.6f, {0.20f, 0.02f, 0.34f}, true, 1.60f, 0.80f, 2},
    {"chuva",      1, 0.90f,   0.f, 0.95f, 1, {0.05f, 0.06f, 0.07f}, 0.40f, 0.45f, 0.8f, 20.f, 0.7f, 320.f, true,  0.0005f, 1.6f, {0.10f, 0.14f, 0.20f}, true, 0.80f, 1.00f, 1},
    {"nevoa",      2, 0.90f,   0.f, 1.00f, 1, {0.34f, 0.36f, 0.39f}, 0.80f, 0.00f, 0.6f, 20.f, 0.0f, 260.f, true,  0.0011f, 2.0f, {0.50f, 0.55f, 0.62f}, true, 0.60f, 1.10f, 0},
};

f32 sat(f32 v) noexcept { return std::clamp(v, 0.0f, 1.0f); }
Vec3 mul(Vec3 a, Vec3 b) noexcept { return Vec3{a.x * b.x, a.y * b.y, a.z * b.z}; }
Vec3 mix(Vec3 a, Vec3 b, f32 t) noexcept { return a + (b - a) * t; }
f32 lum(Vec3 c) noexcept { return 0.2126f * c.x + 0.7152f * c.y + 0.0722f * c.z; }

/// O panorama reduzido de um estúdio, o difuso em SH e a direção da luz.
struct Panorama {
    static constexpr u32 W = 192, H = 96;
    std::vector<Vec3> px;        ///< nítido (reflexo)
    std::array<Vec3, 9> sh{};    ///< irradiância/π já pronta para avaliar
    Vec3 sun{0.0f, 1.0f, 0.0f};
    f32 key = 0.0f;              ///< quanto da luz vem de um lado só (0..1)

    [[nodiscard]] Vec3 at(Vec3 d, f32 rot) const noexcept {
        f32 u = std::atan2(d.x, -d.z) / kTwoPi + 0.5f + rot;
        u -= std::floor(u);
        const f32 v = std::acos(std::clamp(d.y, -1.0f, 1.0f)) / kPi;
        const f32 fx = u * W - 0.5f, fy = std::clamp(v * H - 0.5f, 0.0f, static_cast<f32>(H - 1));
        const i32 x0 = static_cast<i32>(std::floor(fx)), y0 = static_cast<i32>(fy);
        const f32 tx = fx - static_cast<f32>(x0), ty = fy - static_cast<f32>(y0);
        const u32 xa = static_cast<u32>((x0 + static_cast<i32>(W)) % static_cast<i32>(W)), xb = (xa + 1) % W;
        const u32 ya = static_cast<u32>(y0), yb = std::min(ya + 1, H - 1);
        return mix(mix(px[ya * W + xa], px[ya * W + xb], tx), mix(px[yb * W + xa], px[yb * W + xb], tx), ty);
    }
    [[nodiscard]] Vec3 irradiance(Vec3 n) const noexcept {
        Vec3 e = sh[0] + sh[1] * n.y + sh[2] * n.z + sh[3] * n.x + sh[4] * (n.x * n.y) + sh[5] * (n.y * n.z)
               + sh[6] * (3.0f * n.z * n.z - 1.0f) + sh[7] * (n.x * n.z) + sh[8] * (n.x * n.x - n.y * n.y);
        return Vec3{std::max(e.x, 0.0f), std::max(e.y, 0.0f), std::max(e.z, 0.0f)};
    }
};

/// O estúdio neutro (preset 0): céu claro em cima, chão escuro e uma caixa de luz.
Vec3 neutral(Vec3 d) noexcept {
    const Vec3 top{0.85f, 0.87f, 0.92f}, horizon{0.42f, 0.42f, 0.44f}, ground{0.10f, 0.10f, 0.11f};
    Vec3 c = d.y >= 0.0f ? mix(horizon, top, std::pow(sat(d.y), 0.6f)) : mix(horizon, ground, std::pow(sat(-d.y), 0.45f));
    const f32 a = std::acos(std::clamp(d.dot(Vec3{-0.5f, 0.7f, 0.5f}.normalized()), -1.0f, 1.0f));
    return c + Vec3{3.2f, 3.1f, 3.0f} * sat((0.42f - a) / 0.12f);
}

Panorama build(u32 preset) {
    Panorama p;
    p.px.resize(static_cast<usize>(Panorama::W) * Panorama::H);
    const std::shared_ptr<HdriPixels> src = preset ? generate_studio_hdri(preset, 512) : nullptr;
    for (u32 y = 0; y < Panorama::H; ++y)
        for (u32 x = 0; x < Panorama::W; ++x) {
            const f32 theta = kPi * (static_cast<f32>(y) + 0.5f) / Panorama::H, phi = kTwoPi * ((static_cast<f32>(x) + 0.5f) / Panorama::W - 0.5f);
            Vec3 c{};
            if (src && src->width && src->height) {
                // Média da área: a faixa de luz fina não some na redução.
                const u32 x0 = x * src->width / Panorama::W, x1 = std::max((x + 1) * src->width / Panorama::W, x0 + 1);
                const u32 y0 = y * src->height / Panorama::H, y1 = std::max((y + 1) * src->height / Panorama::H, y0 + 1);
                for (u32 sy = y0; sy < y1; ++sy)
                    for (u32 sx = x0; sx < x1; ++sx) {
                        const f32* s = &src->rgb[(static_cast<usize>(sy) * src->width + sx) * 3];
                        c += Vec3{s[0], s[1], s[2]};
                    }
                c = c * (1.0f / static_cast<f32>((x1 - x0) * (y1 - y0)));
            } else {
                c = neutral(Vec3{std::sin(theta) * std::sin(phi), std::cos(theta), -std::sin(theta) * std::cos(phi)});
            }
            p.px[y * Panorama::W + x] = c;
        }
    // Projeção em SH (convolvida com o cosseno, dividida por π).
    Vec3 lean{};
    f32 total = 0.0f;
    for (u32 y = 0; y < Panorama::H; ++y) {
        const f32 theta = kPi * (static_cast<f32>(y) + 0.5f) / Panorama::H;
        const f32 dw = std::sin(theta) * (kPi / Panorama::H) * (kTwoPi / Panorama::W);
        for (u32 x = 0; x < Panorama::W; ++x) {
            const f32 phi = kTwoPi * ((static_cast<f32>(x) + 0.5f) / Panorama::W - 0.5f);
            const Vec3 d{std::sin(theta) * std::sin(phi), std::cos(theta), -std::sin(theta) * std::cos(phi)};
            const Vec3 l = p.px[y * Panorama::W + x] * dw;
            p.sh[0] += l * 0.079577f;                       // Y00² · A0/π
            p.sh[1] += l * (0.159155f * d.y);               // Y1² · A1/π
            p.sh[2] += l * (0.159155f * d.z);
            p.sh[3] += l * (0.159155f * d.x);
            p.sh[4] += l * (0.298416f * d.x * d.y);         // Y2² · A2/π
            p.sh[5] += l * (0.298416f * d.y * d.z);
            p.sh[6] += l * (0.024868f * (3.0f * d.z * d.z - 1.0f));
            p.sh[7] += l * (0.298416f * d.x * d.z);
            p.sh[8] += l * (0.074604f * (d.x * d.x - d.y * d.y));
            const f32 e = lum(l);
            if (d.y > 0.0f) { lean += d * e; total += e; }
        }
    }
    const f32 len = lean.length();
    if (len > 1e-6f) p.sun = lean * (1.0f / len);
    p.key = total > 1e-6f ? sat((len / total - 0.5f) * 2.0f) : 0.0f;
    return p;
}

const Panorama& panorama(u32 preset) {
    static std::mutex mutex;
    static std::array<std::unique_ptr<Panorama>, kStudioPresetCount> cache;
    std::lock_guard<std::mutex> lock(mutex);
    auto& slot = cache[std::min(preset, kStudioPresetCount - 1)];
    if (!slot) slot = std::make_unique<Panorama>(build(preset));
    return *slot;
}

struct Ball {
    Vec3 center;
    f32 radius;
    bool chrome;
};
constexpr Ball kBalls[2] = {{Vec3{-0.62f, 0.62f, 0.0f}, 0.62f, true}, {Vec3{0.66f, 0.46f, 0.42f}, 0.46f, false}};

bool hit(const Ball& b, Vec3 o, Vec3 d, f32& t) noexcept {
    const Vec3 oc = o - b.center;
    const f32 h = oc.dot(d), q = h * h - (oc.dot(oc) - b.radius * b.radius);
    if (q <= 0.0f) return false;
    const f32 r = -h - std::sqrt(q);
    if (r <= 1e-3f || r >= t) return false;
    t = r;
    return true;
}

struct CardScene {
    const Panorama& pano;
    SceneMood mood;
    f32 rot;
    Vec3 backdrop;
    bool sky;   ///< o fundo mostra o panorama (cartão de luz e ambiente com céu)
};

/// Quanto da luz chega em `p`: sombra da luz principal × contato com as bolas.
f32 shadow(const CardScene& s, Vec3 p, Vec3 sun, f32 contact) noexcept {
    f32 v = 1.0f;
    for (const Ball& b : kBalls) {
        const Vec3 to = b.center - p;
        const f32 along = to.dot(sun);
        if (along > 0.0f) {
            const f32 miss = std::sqrt(std::max(to.dot(to) - along * along, 0.0f)) / b.radius;
            v *= 1.0f - 0.85f * s.pano.key * sat((1.15f - miss) / 0.5f);
        }
        const f32 d2 = to.dot(to) / (b.radius * b.radius);
        v *= 1.0f - 0.75f * contact * std::exp(-1.1f * std::max(d2 - 1.0f, 0.0f));
    }
    return v;
}

/// Névoa até a distância `t` da cena do cartão (o chão some na mesma cor do céu).
constexpr f32 kFogFar = 11.0f;
f32 fog_amount(const SceneMood& m, f32 t) noexcept { return 1.0f - std::exp(-m.fogDensity * 130.0f * std::min(t, kFogFar)); }

Vec3 sky_of(const CardScene& s, Vec3 d) noexcept {
    Vec3 c = s.sky ? s.pano.at(d, s.rot) : s.backdrop;
    return s.mood.fog ? mix(c, s.mood.fogColor, fog_amount(s.mood, kFogFar) * std::exp(-2.5f * std::max(d.y, 0.0f))) : c;
}

Vec3 trace(const CardScene& s, Vec3 o, Vec3 d, u32 depth) noexcept {
    const f32 ca = std::cos(-s.rot * kTwoPi), sa = std::sin(-s.rot * kTwoPi);
    const Vec3 sun{ca * s.pano.sun.x - sa * s.pano.sun.z, s.pano.sun.y, sa * s.pano.sun.x + ca * s.pano.sun.z};
    const auto unturn = [&](Vec3 n) { return Vec3{ca * n.x + sa * n.z, n.y, -sa * n.x + ca * n.z}; };
    f32 t = 1e9f;
    const Ball* ball = nullptr;
    for (const Ball& b : kBalls) if (hit(b, o, d, t)) ball = &b;
    const bool floor = s.mood.floorMode != 0 && d.y < -1e-4f && -o.y / d.y < t;
    if (floor) { t = -o.y / d.y; ball = nullptr; }
    Vec3 c;
    if (ball) {
        const Vec3 p = o + d * t, n = (p - ball->center) * (1.0f / ball->radius);
        const Vec3 r = d - n * (2.0f * d.dot(n));
        const f32 f = std::pow(1.0f - sat(-d.dot(n)), 5.0f);
        // Debaixo da bola o chão escurece.
        const f32 ground = s.mood.floorMode ? mix(Vec3{0.45f, 0, 0}, Vec3{1, 0, 0}, sat((p.y) / (1.2f * ball->radius))).x : 1.0f;
        if (ball->chrome) {
            c = depth < 2 ? trace(s, p, r, depth + 1) : s.pano.at(r, s.rot);
            if (!s.sky && (r.y >= 0.0f || !s.mood.floorMode)) c = s.pano.at(r, s.rot);
            c = mul(c, mix(Vec3{0.80f, 0.81f, 0.83f}, Vec3{1, 1, 1}, f)) * s.mood.intensity;
        } else {
            const Vec3 spec = s.pano.at(r, s.rot);
            c = mix(mul(s.pano.irradiance(unturn(n)), Vec3{0.80f, 0.80f, 0.80f}) * ground, spec, 0.04f + 0.5f * f) * s.mood.intensity;
        }
    } else if (floor) {
        const Vec3 p = o + d * t;
        const f32 dist = std::sqrt(p.x * p.x + p.z * p.z);
        const f32 v = shadow(s, p, sun, s.mood.floorContact);
        const f32 keep = std::exp(-std::pow(dist / (0.9f + 0.28f * s.mood.floorFade), 2.0f));
        const Vec3 back = sky_of(s, Vec3{d.x, std::fabs(d.y) * 0.4f, d.z}.normalized());
        if (s.mood.floorMode == 2) return back * (1.0f - 0.8f * (1.0f - v) * keep);
        c = mul(s.pano.irradiance(Vec3{0, 1, 0}), s.mood.floorColor) * (v * s.mood.intensity);
        f32 refl = s.mood.floorReflectivity;
        if (s.mood.wetness > 0.0f) {
            // Poças: ondas largas decidem onde molha.
            const f32 w = std::sin(p.x * 2.3f + 1.7f * std::sin(p.z * 1.9f)) + std::sin(p.z * 2.9f + 1.1f * p.x);
            const f32 pool = sat((w * 0.5f + 2.0f * s.mood.wetness - 1.0f) * 3.0f);
            refl = mix(Vec3{refl, 0, 0}, Vec3{0.95f, 0, 0}, pool).x;
            c = c * (1.0f - 0.6f * pool);
        }
        if (refl > 0.01f && depth < 2) {
            const f32 fres = refl * (0.45f + 0.55f * std::pow(1.0f - sat(-d.y), 3.0f));
            Vec3 r = trace(s, p + Vec3{0, 1e-3f, 0}, Vec3{d.x, -d.y, d.z}, depth + 1);
            // Chão áspero: o reflexo perde o contraste.
            r = mix(r, s.pano.irradiance(Vec3{0, 1, 0}) * s.mood.intensity, sat(s.mood.floorRoughness * 1.4f) * 0.8f);
            c = mix(c, r, fres);
        }
        c = mix(back, c, keep);
    } else {
        c = sky_of(s, d);
        return s.sky ? c * s.mood.intensity : c;
    }
    if (s.mood.fog) c = mix(c, s.mood.fogColor, fog_amount(s.mood, t));
    return c;
}

f32 filmic(f32 x) noexcept {
    x = std::max(x, 0.0f) * 0.8f;
    return sat((x * (2.51f * x + 0.03f)) / (x * (2.43f * x + 0.59f) + 0.14f));
}

} // namespace

const SceneMood& scene_mood(u32 index) noexcept { return kMoods[index < kSceneMoodCount ? index : 0]; }

std::vector<u8> render_scene_card(SceneCard kind, u32 index, u32 w, u32 h) {
    if (w < kSceneCardMinSide || h < kSceneCardMinSide || w > kSceneCardMaxSide || h > kSceneCardMaxSide) return {};
    SceneMood mood = kMoods[0];
    bool sky = false;
    switch (kind) {
        case SceneCard::Mood:
            if (index >= kSceneMoodCount) return {};
            mood = kMoods[index];
            sky = mood.studio == static_cast<u32>(StudioPreset::SkySun);
            break;
        case SceneCard::Light:
            if (index >= kStudioPresetCount) return {};
            mood.studio = index;
            mood.floorMode = 1;
            mood.floorColor = Vec3{0.18f, 0.18f, 0.19f};
            mood.floorReflectivity = 0.1f;
            sky = index == static_cast<u32>(StudioPreset::SkySun);
            break;
        case SceneCard::Floor:
            if (index >= kFloorLookCount) return {};
            mood.studio = static_cast<u32>(StudioPreset::ProductStudio);
            mood.floorMode = index == 0 ? 0u : index == static_cast<u32>(FloorLook::ShadowOnly) ? 2u : 1u;
            mood.floorReflectivity = index == static_cast<u32>(FloorLook::Matte) ? 0.0f : mood.floorReflectivity;
            if (index == static_cast<u32>(FloorLook::Mirror) || index == static_cast<u32>(FloorLook::Wet)) {
                const bool mirror = index == static_cast<u32>(FloorLook::Mirror);
                mood.floorColor = mirror ? kMoods[6].floorColor : Vec3{0.10f, 0.11f, 0.12f};
                mood.floorRoughness = mirror ? 0.06f : 0.4f;
                mood.floorReflectivity = mirror ? 0.9f : 0.2f;
                mood.wetness = mirror ? 0.0f : 0.6f;
                mood.floorFade = 20.0f;
            }
            break;
    }
    const bool dark = mood.studio == static_cast<u32>(StudioPreset::DarkStudio);
    CardScene s{panorama(mood.studio), mood, mood.rotation / 360.0f, dark ? Vec3{0.015f, 0.016f, 0.02f} : Vec3{0.13f, 0.135f, 0.15f}, sky};
    const Vec3 eye{0.05f, 1.05f, 4.3f}, look{0.02f, 0.52f, 0.0f};
    const Vec3 fwd = (look - eye).normalized(), right = fwd.cross(Vec3{0, 1, 0}).normalized(), up = right.cross(fwd);
    const f32 aspect = static_cast<f32>(w) / static_cast<f32>(h), zoom = 0.31f / std::min(aspect / 1.35f, 1.0f);
    std::vector<Vec3> lin(static_cast<usize>(w) * h);
    for (u32 y = 0; y < h; ++y)
        for (u32 x = 0; x < w; ++x) {
            Vec3 c{};
            for (u32 k = 0; k < 4; ++k) {
                const f32 px = (static_cast<f32>(x) + 0.25f + 0.5f * static_cast<f32>(k & 1)) / static_cast<f32>(w) * 2.0f - 1.0f;
                const f32 py = 1.0f - (static_cast<f32>(y) + 0.25f + 0.5f * static_cast<f32>(k >> 1)) / static_cast<f32>(h) * 2.0f;
                Vec3 v = trace(s, eye, (fwd + right * (px * aspect * zoom) + up * (py * zoom)).normalized(), 0);
                // Um ponto de sol não pode estourar a média do pixel.
                const f32 m = std::max({v.x, v.y, v.z, 1.0f});
                c += m > 12.0f ? v * (12.0f / m) : v;
            }
            lin[static_cast<usize>(y) * w + x] = c * (0.25f * mood.exposure);
        }
    if (mood.bloom && mood.bloomIntensity > 0.0f) {
        // Brilho: o que passa do limiar, borrado em duas passadas de caixa.
        std::vector<Vec3> glow(lin.size()), tmp(lin.size());
        for (usize i = 0; i < lin.size(); ++i) {
            const f32 m = std::max({lin[i].x, lin[i].y, lin[i].z});
            glow[i] = m > mood.bloomThreshold ? lin[i] * std::min((m - mood.bloomThreshold) / m, 1.0f) : Vec3{};
            const f32 g = std::max({glow[i].x, glow[i].y, glow[i].z, 1.0f});
            glow[i] = glow[i] * (std::min(g, 4.0f) / g);
        }
        const i32 r = std::max(static_cast<i32>(h) / 14, 1), W = static_cast<i32>(w), H = static_cast<i32>(h);
        for (u32 pass = 0; pass < 2; ++pass) {
            for (i32 y = 0; y < H; ++y)
                for (i32 x = 0; x < W; ++x) {
                    Vec3 a{};
                    for (i32 k = -r; k <= r; ++k) a += glow[static_cast<usize>(y) * w + static_cast<usize>(std::clamp(x + k, 0, W - 1))];
                    tmp[static_cast<usize>(y) * w + static_cast<usize>(x)] = a * (1.0f / static_cast<f32>(2 * r + 1));
                }
            for (i32 y = 0; y < H; ++y)
                for (i32 x = 0; x < W; ++x) {
                    Vec3 a{};
                    for (i32 k = -r; k <= r; ++k) a += tmp[static_cast<usize>(std::clamp(y + k, 0, H - 1)) * w + static_cast<usize>(x)];
                    glow[static_cast<usize>(y) * w + static_cast<usize>(x)] = a * (1.0f / static_cast<f32>(2 * r + 1));
                }
        }
        for (usize i = 0; i < lin.size(); ++i) lin[i] += glow[i] * (0.55f * mood.bloomIntensity);
    }
    const bool golden = mood.toneMapper == 3, punchy = mood.toneMapper == 2;
    std::vector<u8> out(lin.size() * 4);
    for (usize i = 0; i < lin.size(); ++i) {
        Vec3 c = golden ? mul(lin[i], Vec3{1.12f, 0.98f, 0.78f}) : lin[i];
        c = Vec3{filmic(c.x), filmic(c.y), filmic(c.z)};
        if (punchy) { const f32 g = lum(c); c = mix(Vec3{g, g, g}, c, 1.25f); }
        const f32 v[3] = {c.x, c.y, c.z};
        for (u32 k = 0; k < 3; ++k) out[i * 4 + k] = static_cast<u8>(std::lround(sat(Color::linear_to_srgb(sat(v[k]))) * 255.0f));
        out[i * 4 + 3] = 255;
    }
    return out;
}

} // namespace aurea::scene3d
