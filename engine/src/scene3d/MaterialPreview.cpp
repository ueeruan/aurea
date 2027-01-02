// =============================================================================
//  Aurea / scene3d / MaterialPreview.cpp
//
//  A bola de material das listas do painel 3D (MaterialPreview.hpp).
//
//  Estúdio fixo, pensado para ler o material num ícone de 28 pt:
//   · céu em degradê (claro em cima, chão escuro) — o que o metal reflete;
//   · caixa de luz grande em cima à esquerda (a chave), um recorte atrás à
//     direita (separa a borda do fundo) e um rebatedor fraco embaixo.
//  Difuso = cor × (1 − metal) × irradiância; especular = ambiente na direção
//  do reflexo, com as caixas de luz alargadas pela rugosidade (lobo mais
//  largo e mais fraco: cromado mostra a caixa nítida, fosco só um brilho
//  espalhado), × Fresnel de Schlick com F0 = 0,04 × especular no dielétrico
//  e a cor no metal. Tone map ACES (o mesmo "ombro" suave do grupo 3D) e sRGB.
//
//  O mapa de cor entra como decalque na frente da bola (projeção
//  ortográfica): a imagem inteira cabe no hemisfério visível, centro legível
//  e borda comprimida — dá para reconhecer a textura aplicada numa ficha.
// =============================================================================
#include "aurea/scene3d/MaterialPreview.hpp"

#include "aurea/scene3d/MetalFinishes.hpp"
#include "aurea/scene3d/Text3D.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <deque>
#include <mutex>

namespace aurea::scene3d {
namespace {

f32 saturate(f32 v) noexcept { return std::clamp(v, 0.0f, 1.0f); }
Vec3 mul(Vec3 a, Vec3 b) noexcept { return Vec3{a.x * b.x, a.y * b.y, a.z * b.z}; }
Vec3 mix(Vec3 a, Vec3 b, f32 t) noexcept { return a + (b - a) * t; }

f32 to_linear(u8 c) noexcept { return Color::srgb_to_linear(static_cast<f32>(c) / 255.0f); }

/// Caixa de luz do estúdio: direção, raio angular (rad) e radiância.
struct Softbox {
    Vec3 dir;
    f32  radius;
    Vec3 color;
};

const Softbox kSoftboxes[3] = {
    {Vec3{-0.55f, 0.62f, 0.56f}.normalized(), 0.42f, Vec3{5.0f, 4.88f, 4.65f}},    // chave
    {Vec3{0.86f, 0.24f, -0.45f}.normalized(), 0.30f, Vec3{2.1f, 2.2f, 2.45f}},     // recorte
    {Vec3{0.15f, -0.92f, 0.36f}.normalized(), 0.60f, Vec3{0.22f, 0.22f, 0.22f}},  // rebatedor
};

/// Céu do estúdio na direção `d` (Y para cima): o que o reflexo vê.
Vec3 sky(Vec3 d) noexcept {
    const Vec3 top{0.60f, 0.62f, 0.66f}, horizon{0.30f, 0.30f, 0.31f}, ground{0.05f, 0.05f, 0.055f};
    return d.y >= 0.0f ? mix(horizon, top, std::pow(saturate(d.y), 0.6f))
                       : mix(horizon, ground, std::pow(saturate(-d.y), 0.45f));
}

/// Irradiância difusa (já dividida por π) na normal `n`.
Vec3 irradiance(Vec3 n) noexcept {
    const Vec3 up{0.56f, 0.57f, 0.60f}, down{0.10f, 0.10f, 0.105f};
    Vec3 e = mix(down, up, 0.5f + 0.5f * n.y);
    // Luz pequena de radiância L e raio θ: E/π ≈ L · θ² · cos.
    for (const Softbox& s : kSoftboxes) e += s.color * (s.radius * s.radius * std::max(0.0f, n.dot(s.dir)));
    return e;
}

/// Ambiente refletido na direção `r` com rugosidade perceptual `rough`.
Vec3 reflected(Vec3 r, Vec3 n, f32 rough, Vec3 brushAxis, f32 anisotropy) noexcept {
    const f32 a = rough * rough;
    // O degradê é de baixa frequência: borrar = puxar para a irradiância.
    Vec3 c = mix(sky(r), irradiance(n) * 0.85f, saturate(rough * 1.1f));
    for (const Softbox& s : kSoftboxes) {
        const f32 angle = std::acos(std::clamp(r.dot(s.dir), -1.0f, 1.0f));
        f32 width = 1.0f;
        if (anisotropy > 0.0f) {
            const f32 along = (s.dir - r).dot(brushAxis);
            const f32 alongWeight = saturate(along * along / std::max(angle * angle, 1e-4f));
            width += anisotropy * (1.65f * alongWeight - 0.55f);
        }
        const f32 spread = s.radius + 1.6f * a * width + 0.015f;
        const f32 t = angle / spread;
        // Expoente alto = borda nítida (cromado); perto de 2 = gaussiana (fosco).
        const f32 edge = 2.0f + 8.0f * (1.0f - saturate(rough * 2.0f));
        const f32 energy = (s.radius / spread) * (s.radius / spread);
        c += s.color * (energy * std::exp(-std::pow(t, edge)));
    }
    return c;
}

f32 smoothstep(f32 lo, f32 hi, f32 x) noexcept {
    const f32 t = saturate((x - lo) / (hi - lo));
    return t * t * (3.0f - 2.0f * t);
}

f32 fract(f32 v) noexcept { return v - std::floor(v); }

f32 finish_hash(Vec2 p) noexcept {
    const Vec3 h{fract(p.x * 0.1031f), fract(p.y * 0.11369f), fract(p.x * 0.13787f)};
    const f32 d = h.dot(Vec3{h.y, h.z, h.x} + Vec3{19.19f});
    return fract((h.x + h.y + 2.0f * d) * (h.z + d));
}

/// Mirror the shader's value and gradient noise on a projected sphere.
Vec3 finish_noise(Vec2 uv, Vec2 frequency, Vec2 offset, f32 pixelUV) noexcept {
    const f32 fade = 1.0f - smoothstep(0.3f, 0.9f, pixelUV * std::max(frequency.x, frequency.y));
    if (fade <= 0.0f) return {};
    const Vec2 p{uv.x * frequency.x + offset.x, uv.y * frequency.y + offset.y};
    const Vec2 cell{std::floor(p.x), std::floor(p.y)}, f = p - cell;
    const Vec2 blend{f.x * f.x * (3.0f - 2.0f * f.x), f.y * f.y * (3.0f - 2.0f * f.y)};
    const f32 a = finish_hash(cell);
    const f32 b = finish_hash(cell + Vec2{1.0f, 0.0f}) - a;
    const f32 c = finish_hash(cell + Vec2{0.0f, 1.0f}) - a;
    const f32 d = finish_hash(cell + Vec2{1.0f, 1.0f}) - a - b - c;
    return Vec3{a + b * blend.x + c * blend.y + d * blend.x * blend.y - 0.5f,
                6.0f * f.x * (1.0f - f.x) * (b + d * blend.y),
                6.0f * f.y * (1.0f - f.y) * (c + d * blend.x)} * fade;
}

void preview_finish(MetalFinish finish, Vec2 uv, f32 pixelUV,
                    Vec3 tangent, Vec3 bitangent, Vec3& normal, f32& roughness, f32& metallic, Vec3& albedo) noexcept {
    const f32 amount = finish.amount;
    Vec2 slope;
    switch (finish.pattern) {
        case MetalPattern::Brushed: {
            const Vec3 grain = finish_noise(uv, {7, 150}, {}, pixelUV);
            roughness += amount * grain.x * 0.16f;
            slope = {grain.y * 0.008f, grain.z * 0.12f};
            break;
        }
        case MetalPattern::Hammered: {
            const Vec3 dents = finish_noise(uv, {18, 20}, {}, pixelUV);
            const Vec3 grain = finish_noise(uv, {61, 65}, {19.2f, 7.8f}, pixelUV);
            roughness += amount * (dents.x * 0.18f + grain.x * 0.08f);
            slope = Vec2{dents.y, dents.z} * (0.28f + dents.x * 0.16f) + Vec2{grain.y, grain.z} * 0.055f;
            break;
        }
        case MetalPattern::Oxidized: {
            const Vec3 patches = finish_noise(uv, {12, 15}, {}, pixelUV);
            const Vec3 pits = finish_noise(uv, {52, 61}, {5.1f, 14.3f}, pixelUV);
            const f32 oxide = amount * smoothstep(-0.14f, 0.34f, patches.x + pits.x * 0.35f);
            roughness += oxide * 0.33f;
            metallic *= 1.0f - oxide * 0.62f;
            albedo = albedo * (1.0f - oxide * 0.66f);
            slope = Vec2{pits.y, pits.z} * (0.05f + oxide * 0.10f);
            break;
        }
        case MetalPattern::Smooth:
            break;
    }
    normal = (normal + (tangent * slope.x + bitangent * slope.y) * amount).normalized();
    roughness = std::clamp(roughness, 0.045f, 1.0f);
}

// --- Material avançado -----------------------------------------------------------

f32 cell_hash(i32 x, i32 y) noexcept { return finish_hash(Vec2{static_cast<f32>(x) + 311.0f, static_cast<f32>(y) + 173.0f}); }

/// Soma de escalas em −0,5..0,5 (aprox.).
f32 soft_noise(Vec2 p, f32 pixel) noexcept {
    f32 sum = 0.0f, gain = 0.6f, scale = 1.0f;
    for (u32 k = 0; k < 3; ++k, gain *= 0.5f, scale *= 2.03f)
        sum += gain * finish_noise(p, {scale, scale}, {17.3f * static_cast<f32>(k + 1), 9.1f}, pixel).x;
    return sum;
}

/// O que o desenho e as imperfeições mudam num ponto da bola: a mesma ideia do
/// pbr_surface.glsl, resumida para um ícone (escalas maiores, sem as miúdas).
struct BallSurface { Vec3 color; f32 metallic, roughness, coat; Vec2 slope; };
void preview_surface(const MaterialBall& m, Vec2 at, f32 up, f32 pixel, BallSurface& s) noexcept {
    const auto lobe = [&m](MaterialLobe id) { return m.lobes[lobe_index(id)]; };
    const f32 amount = saturate(lobe(MaterialLobe::PatternAmount)), scale = lobe(MaterialLobe::PatternScale);
    if (m.surface.pattern != SurfacePattern::None && amount > 0.0f) {
        const Vec2 p{at.x * scale, at.y * scale};
        const f32 px = pixel * scale;
        const f32 warp = soft_noise(p * 1.8f, px * 1.8f);
        const Vec3 second = mul(m.surface.second, s.color);
        const auto grain = [&](f32 freq) { return finish_noise(p, {freq, freq}, {3.0f, 8.0f}, px); };
        switch (m.surface.pattern) {
            case SurfacePattern::Wood: {
                const f32 ring = fract(Vec2{p.x * 0.35f + 0.9f, p.y + 1.7f}.length() * 3.6f + warp * 1.6f);
                s.color = mix(s.color, second, amount * saturate(smoothstep(0.15f, 0.8f, ring) * (1.0f - smoothstep(0.86f, 1.0f, ring))
                                                                 + finish_noise(p, {2.0f, 26.0f}, {}, px).x * 0.6f));
                break;
            }
            case SurfacePattern::Marble: {
                const f32 vein = std::exp(-std::fabs(finish_noise(p, {1.6f, 1.6f}, {warp * 2.4f, warp * 1.7f}, px).x) * 20.0f);
                s.color = mix(s.color, second, amount * saturate(vein * (0.6f + warp * 1.4f) + 0.12f * (warp + 0.3f)));
                break;
            }
            case SurfacePattern::Concrete: {
                const Vec3 g = grain(20.0f);
                s.color = mix(s.color, second, amount * saturate(0.35f + warp * 1.5f)) * (1.0f + amount * g.x * 0.35f);
                s.slope += Vec2{g.y, g.z} * (0.10f * amount);
                break;
            }
            case SurfacePattern::Leather: case SurfacePattern::Skin: {
                const f32 cells = m.surface.pattern == SurfacePattern::Skin ? 16.0f : 9.0f;
                const Vec2 q = p * cells;
                const i32 cx = static_cast<i32>(std::floor(q.x)), cy = static_cast<i32>(std::floor(q.y));
                f32 d1 = 9.0f, d2 = 9.0f;
                Vec2 v1{}, v2{};
                for (i32 y = cy - 1; y <= cy + 1; ++y) for (i32 x = cx - 1; x <= cx + 1; ++x) {
                    const Vec2 v{static_cast<f32>(x) + 0.15f + 0.7f * cell_hash(x, y) - q.x,
                                 static_cast<f32>(y) + 0.15f + 0.7f * cell_hash(y + 57, x) - q.y};
                    const f32 d = v.length();
                    if (d < d1) { d2 = d1; v2 = v1; d1 = d; v1 = v; } else if (d < d2) { d2 = d; v2 = v; }
                }
                const f32 depth = m.surface.pattern == SurfacePattern::Skin ? 0.25f : 1.0f;
                const f32 edge = 1.0f - smoothstep(0.0f, 0.34f, d2 - d1);
                s.color = mix(s.color, second, amount * saturate(0.25f + warp * 1.3f)) * (1.0f - amount * edge * 0.38f * depth);
                s.slope += (v1 * (1.0f / std::max(d1, 1e-3f)) - v2 * (1.0f / std::max(d2, 1e-3f))) * (0.35f * edge * amount * depth);
                break;
            }
            case SurfacePattern::Fabric: {
                const Vec2 q = p * 11.0f;
                const f32 cx = std::floor(q.x), cy = std::floor(q.y), fx = q.x - cx - 0.5f, fy = q.y - cy - 0.5f;
                const bool over = std::fmod(std::fabs(cx + cy), 2.0f) < 0.5f;
                const f32 thread = std::cos((over ? fx : fy) * kPi) * std::cos((over ? fy : fx) * 0.7f * kPi);
                s.color = mix(s.color, second, amount * saturate(0.2f + warp * 0.6f)) * (1.0f + amount * (thread - 0.62f) * 0.9f);
                break;
            }
            case SurfacePattern::Flakes: {
                const f32 flake = cell_hash(static_cast<i32>(std::floor(p.x * 34.0f)), static_cast<i32>(std::floor(p.y * 34.0f)));
                s.color = s.color * (1.0f + amount * (flake - 0.5f) * 0.9f);
                s.slope += Vec2{flake - 0.5f, fract(flake * 7.0f) - 0.5f} * (0.35f * amount);
                break;
            }
            case SurfacePattern::Ice: {
                const f32 line = std::exp(-std::fabs(finish_noise(p, {2.6f, 2.6f}, {warp * 2.2f, 1.0f}, px).x) * 45.0f);
                s.color = mix(s.color, second, amount * line);
                s.roughness += amount * 0.35f * line;
                break;
            }
            case SurfacePattern::Ripples: {
                const Vec3 wave = finish_noise(p, {3.2f, 3.2f}, {}, px);
                s.slope += Vec2{wave.y, wave.z} * (0.22f * amount);
                break;
            }
            case SurfacePattern::Grain: {
                const Vec3 g = grain(26.0f);
                s.slope += Vec2{g.y, g.z} * (0.12f * amount);
                s.roughness += amount * 0.06f * g.x;
                break;
            }
            case SurfacePattern::None: break;
        }
    }
    const f32 scratches = lobe(MaterialLobe::Scratches), dust = lobe(MaterialLobe::Dust);
    const f32 prints = lobe(MaterialLobe::Fingerprints), wear = lobe(MaterialLobe::Wear);
    if (scratches + dust + prints + wear <= 0.0f) return;
    const Vec2 q = at * lobe(MaterialLobe::WearScale);
    const f32 px = pixel * lobe(MaterialLobe::WearScale);
    const f32 patch = soft_noise(q * 2.4f, px * 2.4f);
    if (wear > 0.0f) {
        const f32 worn = wear * smoothstep(0.05f, 0.35f, patch);
        s.color = mix(s.color, s.metallic > 0.5f ? mix(s.color, Vec3{0.92f}, 0.45f) : Vec3{0.62f, 0.60f, 0.57f}, worn * 0.7f);
        s.coat *= 1.0f - worn;
    }
    if (scratches > 0.0f) {
        f32 line = 0.0f;
        for (u32 k = 0; k < 2; ++k) {
            const f32 a = 0.6f + 2.1f * static_cast<f32>(k), c = std::cos(a), z = std::sin(a);
            const Vec2 r{q.x * c + q.y * z, q.y * c - q.x * z};
            line = std::max(line, smoothstep(0.28f, 0.42f, finish_noise(r, {0.9f, 17.0f}, {5.7f * static_cast<f32>(k), 0.0f}, px).x));
        }
        s.color = mix(s.color, s.color * 1.25f + Vec3{0.05f}, line * scratches * 0.7f);
        s.roughness = std::max(s.roughness, 0.38f * line * scratches);
    }
    if (prints > 0.0f) {
        const f32 oval = Vec2{(q.x - 0.25f) * 1.35f, q.y + 0.1f}.length();
        const f32 ridge = 0.5f + 0.5f * std::sin(oval * 60.0f + patch * 5.0f);
        s.roughness = std::max(s.roughness, 0.42f * prints * ridge * (1.0f - smoothstep(0.3f, 0.45f, oval)));
    }
    if (dust > 0.0f) {
        const f32 cover = std::clamp(dust * (smoothstep(-0.15f, 0.95f, up) + 0.12f) * (0.75f + patch * 1.6f), 0.0f, 0.92f);
        s.color = mix(s.color, Vec3{0.42f, 0.39f, 0.35f}, cover);
        s.roughness += (0.95f - s.roughness) * cover;
        s.metallic *= 1.0f - cover;
        s.coat *= 1.0f - cover;
    }
}

/// Filme fino: as MESMAS contas de pbr_lobes.glsl (film_sensitivity e film_fresnel),
/// para a bola mostrar a cor que o modelo vai ter. Mudou lá, muda aqui.
Vec3 film_sensitivity(f32 opd, f32 shift) noexcept {
    const f32 phase = 2.0f * kPi * opd * 1.0e-9f, p2 = phase * phase;
    const auto lobe = [&](f32 value, f32 at, f32 spread) {
        return value * std::sqrt(2.0f * kPi * spread) * std::cos(at * phase + shift) * std::exp(-spread * p2) / 1.0685e-7f;
    };
    const f32 x = lobe(5.4856e-13f, 1.6810e+06f, 4.3278e+09f) + lobe(9.7470e-14f, 2.2399e+06f, 4.5282e+09f);
    const f32 y = lobe(4.4201e-13f, 1.7953e+06f, 9.3046e+09f), z = lobe(5.2481e-13f, 2.2084e+06f, 6.6121e+09f);
    return Vec3{3.2404542f * x - 1.5371385f * y - 0.4985314f * z, -0.9692660f * x + 1.8760108f * y + 0.0415560f * z,
                0.0556434f * x - 0.2040259f * y + 1.0572252f * z};
}

Vec3 film_fresnel(f32 cosine, f32 film, f32 nm, Vec3 f0) noexcept {
    const auto weight = [](f32 c) { return std::pow(saturate(1.0f - c), 5.0f); };
    const f32 ior = 1.0f + (film - 1.0f) * smoothstep(0.0f, 30.0f, nm);
    const f32 cos2Sq = 1.0f - (1.0f - cosine * cosine) / (ior * ior);
    if (cos2Sq <= 0.0f) return Vec3{1.0f};
    const f32 cos2 = std::sqrt(cos2Sq);
    f32 r0 = (ior - 1.0f) / (ior + 1.0f);
    r0 *= r0;
    const f32 R12 = r0 + (1.0f - r0) * weight(cosine), T121 = 1.0f - R12, opd = 2.0f * ior * nm * cos2;
    const Vec3 even[2]{film_sensitivity(opd, kPi), film_sensitivity(2.0f * opd, 2.0f * kPi)};
    const Vec3 odd[2]{film_sensitivity(opd, 2.0f * kPi), film_sensitivity(2.0f * opd, 4.0f * kPi)};
    const auto channel = [&](f32 base, f32 Vec3::*c) {
        const f32 root = std::sqrt(std::clamp(base, 0.0f, 0.9999f)), baseIor = (1.0f + root) / std::max(1.0f - root, 1e-4f);
        f32 r1 = (baseIor - ior) / (baseIor + ior);
        r1 *= r1;
        const f32 R123 = std::clamp(R12 * (r1 + (1.0f - r1) * weight(cos2)), 1e-5f, 0.9999f);
        const f32 Rs = T121 * T121 * (r1 + (1.0f - r1) * weight(cos2)) / (1.0f - R123);
        f32 sum = R12 + Rs, wave = Rs - T121;
        for (u32 m = 0; m < 2; ++m) {
            wave *= std::sqrt(R123);
            sum += 2.0f * wave * (baseIor < ior ? odd[m].*c : even[m].*c);
        }
        return saturate(sum);
    };
    return Vec3{channel(f0.x, &Vec3::x), channel(f0.y, &Vec3::y), channel(f0.z, &Vec3::z)};
}

/// ACES ajustado (Narkowicz): ombro suave, preto e branco estáveis.
f32 aces(f32 x) noexcept {
    x = std::max(0.0f, x) * 0.8f;
    return saturate((x * (2.51f * x + 0.03f)) / (x * (2.43f * x + 0.59f) + 0.14f));
}

u8 encode(f32 linear) noexcept {
    return static_cast<u8>(std::lround(saturate(Color::linear_to_srgb(saturate(linear))) * 255.0f));
}

/// Amostra bilinear do mapa (RGBA8 sRGB → linear, alfa linear).
Vec4 sample(const u8* image, u32 width, u32 height, f32 u, f32 v) noexcept {
    const f32 fx = saturate(u) * static_cast<f32>(width) - 0.5f;
    const f32 fy = saturate(v) * static_cast<f32>(height) - 0.5f;
    const i32 x0 = static_cast<i32>(std::floor(fx)), y0 = static_cast<i32>(std::floor(fy));
    const f32 tx = fx - static_cast<f32>(x0), ty = fy - static_cast<f32>(y0);
    const i32 w = static_cast<i32>(width), h = static_cast<i32>(height);
    auto at = [&](i32 x, i32 y) -> Vec4 {
        x = std::clamp(x, 0, w - 1);
        y = std::clamp(y, 0, h - 1);
        const u8* p = image + (static_cast<usize>(y) * static_cast<usize>(w) + static_cast<usize>(x)) * 4u;
        return Vec4{to_linear(p[0]), to_linear(p[1]), to_linear(p[2]), static_cast<f32>(p[3]) / 255.0f};
    };
    const Vec4 a = at(x0, y0), b = at(x0 + 1, y0), c = at(x0, y0 + 1), d = at(x0 + 1, y0 + 1);
    auto lerp4 = [](const Vec4& p, const Vec4& q, f32 t) {
        return Vec4{p.x + (q.x - p.x) * t, p.y + (q.y - p.y) * t, p.z + (q.z - p.z) * t, p.w + (q.w - p.w) * t};
    };
    return lerp4(lerp4(a, b, tx), lerp4(c, d, tx), ty);
}

/// Cor média do mapa (linear, pesada pelo alfa) numa grade de até 64×64 pontos.
Vec3 average(const u8* image, u32 width, u32 height) noexcept {
    Vec3 sum{};
    f32 weight = 0.0f;
    const u32 sx = std::max(1u, width / 64u), sy = std::max(1u, height / 64u);
    for (u32 y = sy / 2u; y < height; y += sy)
        for (u32 x = sx / 2u; x < width; x += sx) {
            const u8* p = image + (static_cast<usize>(y) * width + x) * 4u;
            const f32 a = static_cast<f32>(p[3]) / 255.0f;
            sum += Vec3{to_linear(p[0]), to_linear(p[1]), to_linear(p[2])} * a;
            weight += a;
        }
    return weight > 0.0f ? sum * (1.0f / weight) : Vec3{1.0f};
}

bool has_image(const MaterialBall& m) noexcept {
    return m.image && m.imageWidth > 0 && m.imageHeight > 0 &&
           (!(has_metal_finish(m.finishProfile) || has_library_surface(m.finishProfile)) || m.authoredBaseColorTexture || m.alphaMode != AlphaMode::Opaque);
}

// --- Cache por receita ------------------------------------------------------------

u64 fnv(u64 h, const void* data, usize n) noexcept {
    const u8* p = static_cast<const u8*>(data);
    for (usize i = 0; i < n; ++i) h = (h ^ p[i]) * 0x100000001B3ull;
    return h;
}
template <class T> u64 fnv_of(u64 h, const T& v) noexcept { return fnv(h, &v, sizeof(T)); }

/// Chave da receita: fatores, tamanho e uma amostra em grade do mapa (64×64
/// pontos no máximo — trocar a imagem muda a chave sem ler 16 MB por pedido).
u64 recipe_key(const MaterialBall& m, u32 size) noexcept {
    u64 h = 0xCBF29CE484222325ull;
    h = fnv_of(h, size);
    const f32 f[13]{m.baseColor.x, m.baseColor.y, m.baseColor.z, m.baseColor.w, m.metallic, m.roughness, m.specular,
                    m.emissive.x, m.emissive.y, m.emissive.z, m.alphaCutoff, m.unlit ? 1.0f : 0.0f,
                    static_cast<f32>(static_cast<u8>(m.alphaMode))};
    h = fnv(h, f, sizeof(f));
    h = fnv_of(h, m.finishProfile);
    h = fnv(h, m.lobes.data(), sizeof(m.lobes));
    h = fnv_of(h, m.surface.pattern);
    h = fnv_of(h, m.authoredBaseColorTexture);
    if (m.toon) {
        const f32 t[7]{m.toonSide.x, m.toonSide.y, m.toonSide.z, m.toonOutline.x, m.toonOutline.y, m.toonOutline.z,
                       m.toonHighlight};
        h = fnv(h, t, sizeof(t));
    }
    const auto map = [&h](const u8* image, u32 width, u32 height) {
        h = fnv_of(h, width);
        h = fnv_of(h, height);
        const u32 sx = std::max(1u, width / 64u), sy = std::max(1u, height / 64u);
        for (u32 y = 0; y < height; y += sy)
            for (u32 x = 0; x < width; x += sx)
                h = fnv(h, image + (static_cast<usize>(y) * width + x) * 4u, 4);
    };
    if (has_image(m)) map(m.image, m.imageWidth, m.imageHeight);
    h = fnv_of(h, m.surface.filmIor);
    h = fnv_of(h, static_cast<u32>(m.averageColor) | static_cast<u32>(m.averageGlow) << 1u);
    if (m.emissiveMapped) {
        h = fnv_of(h, m.emissiveMapped);
        if (m.emissiveImage) map(m.emissiveImage, m.emissiveWidth, m.emissiveHeight);
    }
    return h;
}

struct CachedBall {
    u64 key = 0;
    std::vector<u8> rgba;
};

constexpr usize kCacheBytes = 6u << 20;   // ~170 bolas de 96 px

std::mutex& cache_mutex() { static std::mutex m; return m; }
std::deque<CachedBall>& cache() { static std::deque<CachedBall> c; return c; }

} // namespace

std::vector<u8> render_material_ball(const MaterialBall& m, u32 size) {
    std::vector<u8> out;
    if (size < kMaterialPreviewMinSize || size > kMaterialPreviewMaxSize) return out;
    out.assign(static_cast<usize>(size) * size * 4u, 0);
    const f32 half = static_cast<f32>(size) * 0.5f;
    const f32 radius = half - std::max(1.0f, static_cast<f32>(size) * 0.04f);   // margem para a borda suave
    Vec3 base{saturate(m.baseColor.x), saturate(m.baseColor.y), saturate(m.baseColor.z)};
    const f32 metallic = saturate(m.metallic);
    const f32 rough = std::clamp(m.roughness, 0.045f, 1.0f);
    const f32 specular = saturate(m.specular);
    const bool image = has_image(m) && !m.averageColor;
    const bool profile = has_metal_finish(m.finishProfile) || has_library_surface(m.finishProfile);
    if (has_image(m) && m.averageColor && (!profile || m.authoredBaseColorTexture))
        base = mul(base, average(m.image, m.imageWidth, m.imageHeight));
    const Vec3 evenGlow = m.averageGlow && m.emissiveImage ? average(m.emissiveImage, m.emissiveWidth, m.emissiveHeight) : Vec3{0.0f};
    const auto lobe = [&m](MaterialLobe id) { return m.lobes[lobe_index(id)]; };
    const MetalFinish finish = metal_finish(m.finishProfile);
    const Vec2 direction{std::cos(finish.direction), std::sin(finish.direction)};
    const f32 pixelUV = 0.5f / radius;
    for (u32 py = 0; py < size; ++py) {
        for (u32 px = 0; px < size; ++px) {
            const f32 dx = (static_cast<f32>(px) + 0.5f - half) / radius;
            const f32 dy = (half - static_cast<f32>(py) - 0.5f) / radius;   // Y para cima
            const f32 dist = std::sqrt(dx * dx + dy * dy);
            // Cobertura analítica da borda (1 px de rampa).
            f32 coverage = saturate((1.0f - dist) * radius + 0.5f);
            if (coverage <= 0.0f) continue;
            // Na rampa, sombreia o ponto da borda (normal válida).
            const f32 k = dist > 0.999f ? 0.999f / dist : 1.0f;
            const f32 x = dx * k, y = dy * k;
            const Vec3 n{x, y, std::sqrt(std::max(0.0f, 1.0f - x * x - y * y))};

            Vec3 albedo = base;
            f32 alpha = saturate(m.baseColor.w);
            if (image) {
                const Vec4 t = sample(m.image, m.imageWidth, m.imageHeight, 0.5f + 0.5f * x, 0.5f - 0.5f * y);
                if (!profile || m.authoredBaseColorTexture) albedo = mul(albedo, Vec3{t.x, t.y, t.z});
                alpha *= t.w;
            }
            if (m.alphaMode == AlphaMode::Mask) alpha = alpha >= m.alphaCutoff ? 1.0f : 0.0f;
            else if (m.alphaMode == AlphaMode::Opaque) alpha = 1.0f;
            coverage *= alpha;
            if (coverage <= 0.0f) continue;

            Vec3 c;
            if (m.toon) {
                // Cartoon: anel do contorno por fora; dentro, cel em 2 faixas
                // (frente / lateral) pela luz de cima-esquerda e a faixa clara.
                const f32 inner = 0.82f;
                if (dist > inner) {
                    // Rampa de 1 px entre o anel e o miolo.
                    const f32 ring = saturate((dist - inner) * radius + 0.5f);
                    const Vec3 key{-0.45f, 0.75f, 0.48f};
                    const f32 ndl = (n.x * key.x + n.y * key.y + n.z * key.z);
                    const Vec3 body = ndl > 0.05f ? albedo : m.toonSide;
                    c = mix(body, m.toonOutline, ring);
                } else {
                    const f32 ix = x / inner, iy = y / inner;
                    const Vec3 ni{ix, iy, std::sqrt(std::max(0.0f, 1.0f - ix * ix - iy * iy))};
                    const f32 ndl = ni.x * -0.45f + ni.y * 0.75f + ni.z * 0.48f;
                    c = ndl > 0.05f ? albedo : m.toonSide;
                    // A faixa clara: um crescente perto da borda de cima.
                    const f32 hl = (ni.y > 0.55f && ni.z < 0.8f) ? saturate(m.toonHighlight) : 0.0f;
                    c = mix(c, mix(c, Vec3{1.0f, 1.0f, 1.0f}, 0.7f), hl);
                }
            } else if (m.unlit) {
                // Unlit = cor de exibição (texto, logotipo): sem luz e sem tone map.
                c = albedo;
            } else {
                Vec3 normal = n, brushAxis{};
                f32 surfaceRoughness = rough, surfaceMetallic = metallic;
                if (finish.amount > 0.0f || finish.anisotropy > 0.0f) {
                    const Vec3 tangent = Vec3{n.z, 0.0f, -n.x}.normalized();
                    const Vec3 bitangent = n.cross(tangent);
                    brushAxis = tangent * direction.x + bitangent * direction.y;
                    const Vec3 across = n.cross(brushAxis);
                    const Vec2 uv{0.5f + 0.5f * x, 0.5f - 0.5f * y};
                    const Vec2 oriented{direction.x * uv.x + direction.y * uv.y,
                                        direction.x * uv.y - direction.y * uv.x};
                    preview_finish(finish, oriented, pixelUV, brushAxis, across, normal, surfaceRoughness, surfaceMetallic, albedo);
                }
                BallSurface local{albedo, surfaceMetallic, surfaceRoughness, 1.0f, {}};
                preview_surface(m, Vec2{x, y}, n.y, 1.0f / radius, local);
                albedo = local.color;
                surfaceMetallic = saturate(local.metallic);
                surfaceRoughness = std::clamp(local.roughness, 0.045f, 1.0f);
                if (local.slope.x != 0.0f || local.slope.y != 0.0f)
                    normal = (normal - Vec3{local.slope.x, local.slope.y, 0.0f}).normalized();
                const f32 grain = lobe(MaterialLobe::Anisotropy);
                if (finish.anisotropy <= 0.0f && grain > 0.0f) {
                    const f32 a = lobe(MaterialLobe::AnisotropyAngle) * kPi;
                    const Vec3 tangent = Vec3{n.z, 0.0f, -n.x}.normalized();
                    brushAxis = tangent * std::cos(a) + n.cross(tangent) * std::sin(a);
                }
                const f32 nv = std::max(normal.z, 1e-4f);
                const Vec3 r = (normal * (2.0f * nv) - Vec3{0.0f, 0.0f, 1.0f}).normalized();
                Vec3 f0 = mix(Vec3{0.04f * specular}, albedo, surfaceMetallic);
                if (const f32 film = lobe(MaterialLobe::Iridescence); film > 0.0f) {
                    const f32 w = std::pow(1.0f - nv, 5.0f), under = specular + (1.0f - specular) * surfaceMetallic;
                    const Vec3 seen = film_fresnel(nv, film_ior(m.surface.filmIor, surfaceMetallic), lobe(MaterialLobe::FilmThickness), f0);
                    const auto facing = [&](f32 c) { return saturate((c - w * under) / std::max(1.0f - w, 1e-3f)); };
                    f0 = mix(f0, Vec3{facing(seen.x), facing(seen.y), facing(seen.z)}, saturate(film));
                }
                const f32 f90 = std::max(1.0f - surfaceRoughness, std::max(f0.x, std::max(f0.y, f0.z)));
                const f32 fres = std::pow(1.0f - nv, 5.0f);
                const Vec3 fr = f0 + (Vec3{f90} - f0) * fres;
                const f32 specWeight = surfaceMetallic + (1.0f - surfaceMetallic) * specular;
                const Vec3 diffuse = mul(albedo * (1.0f - surfaceMetallic), irradiance(normal)) * (1.0f - fres * specWeight * 0.5f);
                const Vec3 spec = mul(reflected(r, normal, surfaceRoughness, brushAxis, finish.anisotropy > 0.0f ? finish.anisotropy : grain), fr) * specWeight;
                Vec3 body = diffuse;
                if (const f32 scatter = lobe(MaterialLobe::Subsurface); scatter > 0.0f)   // a luz passa da borda da sombra
                    body = mix(body, mul(albedo * (1.0f - surfaceMetallic), irradiance(mix(normal, kSoftboxes[0].dir, 0.45f).normalized())), scatter * 0.6f);
                if (const f32 fuzz = lobe(MaterialLobe::Sheen); fuzz > 0.0f) {
                    const f32 rim = std::pow(1.0f - nv, 1.0f + 3.0f * (1.0f - lobe(MaterialLobe::SheenRoughness)));
                    body += mul(mix(albedo, Vec3{1.0f}, 0.45f), irradiance(normal)) * (fuzz * rim * 0.7f);
                }
                if (const f32 clear = saturate(lobe(MaterialLobe::Transmission)) * (1.0f - surfaceMetallic); clear > 0.0f) {
                    // A bola de vidro mostra o estúdio de cabeça para baixo.
                    const Vec3 bent = Vec3{-normal.x * 1.1f, -normal.y * 1.1f, -1.0f + 1.1f * (normal.x * normal.x + normal.y * normal.y)}.normalized();
                    const Vec3 behind = reflected(bent, bent, std::max(surfaceRoughness, 0.05f), Vec3{}, 0.0f);
                    body = mix(body, mul(mul(behind, albedo), m.surface.medium) * (1.0f - fres), clear);
                }
                Vec3 glow = m.emissive;
                if (m.emissiveMapped && m.averageGlow) {
                    glow = mul(glow, evenGlow);
                } else if (m.emissiveMapped) {
                    const Vec4 t = m.emissiveImage ? sample(m.emissiveImage, m.emissiveWidth, m.emissiveHeight, 0.5f + 0.5f * x, 0.5f - 0.5f * y) : Vec4{};
                    glow = mul(glow, Vec3{t.x, t.y, t.z});
                }
                Vec3 hdr = body + spec + glow;
                if (const f32 coat = saturate(lobe(MaterialLobe::Clearcoat)) * local.coat; coat > 0.0f) {
                    const f32 nc = std::max(n.z, 1e-4f), fc = coat * (0.04f + 0.96f * std::pow(1.0f - nc, 5.0f));
                    const Vec3 rc = (n * (2.0f * nc) - Vec3{0.0f, 0.0f, 1.0f}).normalized();
                    hdr = hdr * (1.0f - fc) + reflected(rc, n, std::max(lobe(MaterialLobe::ClearcoatRoughness), 0.045f), Vec3{}, 0.0f) * fc;
                }
                c = Vec3{aces(hdr.x), aces(hdr.y), aces(hdr.z)};
            }
            u8* o = &out[(static_cast<usize>(py) * size + px) * 4u];
            o[0] = encode(c.x);
            o[1] = encode(c.y);
            o[2] = encode(c.z);
            o[3] = static_cast<u8>(std::lround(saturate(coverage) * 255.0f));
        }
    }
    return out;
}

std::vector<u8> material_ball_cached(const MaterialBall& m, u32 size) {
    const u64 key = recipe_key(m, size);
    {
        std::lock_guard<std::mutex> lock(cache_mutex());
        auto& c = cache();
        for (auto it = c.begin(); it != c.end(); ++it) {
            if (it->key != key) continue;
            CachedBall hit = std::move(*it);
            c.erase(it);
            c.push_front(std::move(hit));
            return c.front().rgba;
        }
    }
    std::vector<u8> rgba = render_material_ball(m, size);
    if (rgba.empty()) return rgba;
    std::lock_guard<std::mutex> lock(cache_mutex());
    auto& c = cache();
    c.push_front(CachedBall{key, rgba});
    usize bytes = 0;
    for (const CachedBall& b : c) bytes += b.rgba.size();
    while (bytes > kCacheBytes && c.size() > 1) {
        bytes -= c.back().rgba.size();
        c.pop_back();
    }
    return rgba;
}

MaterialBall material_ball_of(const SceneAsset& asset, const Material& m) noexcept {
    MaterialBall b;
    b.baseColor = m.baseColor;
    b.metallic = m.metallic;
    b.roughness = m.roughness;
    b.authoredBaseColorTexture = m.authoredBaseColorTexture;
    b.specular = m.specular;
    b.emissive = m.emissive * std::max(0.0f, m.emissiveStrength);
    b.alphaMode = m.alphaMode;
    b.alphaCutoff = m.alphaCutoff;
    b.unlit = m.unlit || m.toon != 0;   // Cartoon: cor chapada de exibição
    const auto map = [&asset](const TextureRef& ref, const u8*& pixels, u32& width, u32& height) {
        if (!ref.valid() || static_cast<usize>(ref.image) >= asset.images.size()) return;
        const Image& img = asset.images[static_cast<usize>(ref.image)];
        const std::vector<u8>& px = img.pixels();
        if (img.width == 0 || img.height == 0 || px.size() < static_cast<usize>(img.width) * img.height * 4u) return;
        pixels = px.data();
        width = img.width;
        height = img.height;
    };
    map(m.baseColorTex, b.image, b.imageWidth, b.imageHeight);
    b.emissiveMapped = m.emissiveTex.valid();
    map(m.emissiveTex, b.emissiveImage, b.emissiveWidth, b.emissiveHeight);
    return b;
}

bool text3d_preset_ball(u32 preset, MaterialBall& out) noexcept {
    Text3DSpec spec;
    if (!apply_text3d_material_preset(spec, preset)) return false;
    // A mesma conversão do build_text3d (make_material): cor e emissão em sRGB.
    out = MaterialBall{};
    out.baseColor = Vec4{Color::srgb_to_linear(spec.color.x), Color::srgb_to_linear(spec.color.y),
                         Color::srgb_to_linear(spec.color.z), 1.0f};
    out.metallic = saturate(spec.metallic);
    out.roughness = saturate(spec.roughness);
    out.specular = saturate(spec.specular);
    out.emissive = Vec3{Color::srgb_to_linear(spec.emissive.x), Color::srgb_to_linear(spec.emissive.y),
                        Color::srgb_to_linear(spec.emissive.z)} * std::max(0.0f, spec.emissiveStrength);
    if (spec.style == kText3DStyleGlow) {
        // Brilho: miolo claro, lateral escura e o anel na cor do halo.
        const Vec4 side = text3d_glow_side(spec);
        const auto linear = [](Vec4 c) { return Vec3{Color::srgb_to_linear(c.x), Color::srgb_to_linear(c.y), Color::srgb_to_linear(c.z)}; };
        out.toon = true;
        out.toonSide = linear(side);
        out.toonOutline = linear(spec.glowColor);
        out.toonHighlight = 1.0f;
        out.emissive = Vec3{0.0f, 0.0f, 0.0f};
    }
    if (spec.style == kText3DStyleCartoon) {
        const Vec4 side = text3d_cartoon_side(spec);
        out.toon = true;
        out.toonSide = Vec3{Color::srgb_to_linear(side.x), Color::srgb_to_linear(side.y), Color::srgb_to_linear(side.z)};
        out.toonOutline = Vec3{Color::srgb_to_linear(spec.outlineColor.x), Color::srgb_to_linear(spec.outlineColor.y),
                               Color::srgb_to_linear(spec.outlineColor.z)};
        out.toonHighlight = saturate(spec.toonHighlight);
        out.emissive = Vec3{0.0f, 0.0f, 0.0f};
    }
    return true;
}

} // namespace aurea::scene3d
