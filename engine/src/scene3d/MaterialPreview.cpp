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

/// ACES ajustado (Narkowicz): ombro suave, preto e branco estáveis.
f32 aces(f32 x) noexcept {
    x = std::max(0.0f, x) * 0.8f;
    return saturate((x * (2.51f * x + 0.03f)) / (x * (2.43f * x + 0.59f) + 0.14f));
}

u8 encode(f32 linear) noexcept {
    return static_cast<u8>(std::lround(saturate(Color::linear_to_srgb(saturate(linear))) * 255.0f));
}

/// Amostra bilinear do mapa (RGBA8 sRGB → linear, alfa linear).
Vec4 sample(const MaterialBall& m, f32 u, f32 v) noexcept {
    const f32 fx = saturate(u) * static_cast<f32>(m.imageWidth) - 0.5f;
    const f32 fy = saturate(v) * static_cast<f32>(m.imageHeight) - 0.5f;
    const i32 x0 = static_cast<i32>(std::floor(fx)), y0 = static_cast<i32>(std::floor(fy));
    const f32 tx = fx - static_cast<f32>(x0), ty = fy - static_cast<f32>(y0);
    const i32 w = static_cast<i32>(m.imageWidth), h = static_cast<i32>(m.imageHeight);
    auto at = [&](i32 x, i32 y) -> Vec4 {
        x = std::clamp(x, 0, w - 1);
        y = std::clamp(y, 0, h - 1);
        const u8* p = m.image + (static_cast<usize>(y) * static_cast<usize>(w) + static_cast<usize>(x)) * 4u;
        return Vec4{to_linear(p[0]), to_linear(p[1]), to_linear(p[2]), static_cast<f32>(p[3]) / 255.0f};
    };
    const Vec4 a = at(x0, y0), b = at(x0 + 1, y0), c = at(x0, y0 + 1), d = at(x0 + 1, y0 + 1);
    auto lerp4 = [](const Vec4& p, const Vec4& q, f32 t) {
        return Vec4{p.x + (q.x - p.x) * t, p.y + (q.y - p.y) * t, p.z + (q.z - p.z) * t, p.w + (q.w - p.w) * t};
    };
    return lerp4(lerp4(a, b, tx), lerp4(c, d, tx), ty);
}

bool has_image(const MaterialBall& m) noexcept {
    return m.image && m.imageWidth > 0 && m.imageHeight > 0 &&
           (!has_metal_finish(m.finishProfile) || m.authoredBaseColorTexture || m.alphaMode != AlphaMode::Opaque);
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
    h = fnv_of(h, m.authoredBaseColorTexture);
    if (m.toon) {
        const f32 t[7]{m.toonSide.x, m.toonSide.y, m.toonSide.z, m.toonOutline.x, m.toonOutline.y, m.toonOutline.z,
                       m.toonHighlight};
        h = fnv(h, t, sizeof(t));
    }
    if (has_image(m)) {
        h = fnv_of(h, m.imageWidth);
        h = fnv_of(h, m.imageHeight);
        const u32 sx = std::max(1u, m.imageWidth / 64u), sy = std::max(1u, m.imageHeight / 64u);
        for (u32 y = 0; y < m.imageHeight; y += sy)
            for (u32 x = 0; x < m.imageWidth; x += sx)
                h = fnv(h, m.image + (static_cast<usize>(y) * m.imageWidth + x) * 4u, 4);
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
    const Vec3 base{saturate(m.baseColor.x), saturate(m.baseColor.y), saturate(m.baseColor.z)};
    const f32 metallic = saturate(m.metallic);
    const f32 rough = std::clamp(m.roughness, 0.045f, 1.0f);
    const f32 specular = saturate(m.specular);
    const bool image = has_image(m);
    const bool profile = has_metal_finish(m.finishProfile);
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
                const Vec4 t = sample(m, 0.5f + 0.5f * x, 0.5f - 0.5f * y);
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
                const f32 nv = std::max(normal.z, 1e-4f);
                const Vec3 r = (normal * (2.0f * nv) - Vec3{0.0f, 0.0f, 1.0f}).normalized();
                const Vec3 f0 = mix(Vec3{0.04f * specular}, albedo, surfaceMetallic);
                const f32 f90 = std::max(1.0f - surfaceRoughness, std::max(f0.x, std::max(f0.y, f0.z)));
                const f32 fres = std::pow(1.0f - nv, 5.0f);
                const Vec3 fr = f0 + (Vec3{f90} - f0) * fres;
                const f32 specWeight = surfaceMetallic + (1.0f - surfaceMetallic) * specular;
                const Vec3 diffuse = mul(albedo * (1.0f - surfaceMetallic), irradiance(normal)) * (1.0f - fres * specWeight * 0.5f);
                const Vec3 spec = mul(reflected(r, normal, surfaceRoughness, brushAxis, finish.anisotropy), fr) * specWeight;
                const Vec3 hdr = diffuse + spec + m.emissive;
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
    if (m.baseColorTex.valid() && static_cast<usize>(m.baseColorTex.image) < asset.images.size()) {
        const Image& img = asset.images[static_cast<usize>(m.baseColorTex.image)];
        const std::vector<u8>& px = img.pixels();
        if (img.width > 0 && img.height > 0 && px.size() >= static_cast<usize>(img.width) * img.height * 4u) {
            b.image = px.data();
            b.imageWidth = img.width;
            b.imageHeight = img.height;
        }
    }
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
