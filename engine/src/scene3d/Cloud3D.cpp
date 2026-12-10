// =============================================================================
//  Aurea / scene3d / Cloud3D.cpp — ver Cloud3D.hpp.
//
//  Os números dos tipos vêm de como cada nuvem é descrita na meteorologia
//  (forma, altura relativa, espessura, bordas), não de outro aplicativo.
//  Espaço da caixa: p ∈ [−0,5; 0,5]³ (Y para cima). Espaço do ruído: q = p·dims
//  (dims = tamanho da caixa em unidades da camada), então o ruído tem o mesmo
//  tamanho em qualquer proporção e em qualquer sub-nuvem do banco.
// =============================================================================
#include "aurea/scene3d/Cloud3D.hpp"

#include "aurea/effects/Parameter.hpp"
#include "aurea/timeline/Layer.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>

namespace aurea::scene3d::cloud3d {
namespace {

constexpr f32 kTau = 6.28318530718f;

// Regras de onde os lóbulos nascem.
enum class Layout : u32 { Dome, Tower, Cells, Patches, Sheet, Lens, Streaks, Anvil, Pouches, Wedge, Tube, Ground, Plume };

struct Preset {
    Vec3 dims{1.f, .6f, .8f};      ///< caixa (unidades da camada)
    f32 lobes = 8.f;               ///< quantos lóbulos
    f32 radius = .2f;              ///< raio do lóbulo (q)
    Layout layout = Layout::Dome;
    Vec3 aniso{1.f, 1.f, 1.f};     ///< métrica do lóbulo (>1 achata naquele eixo)
    f32 sheet = 0.f;               ///< força da lâmina horizontal
    f32 sheetY = 0.f;              ///< centro da lâmina (fração da altura, −0,5..0,5)
    f32 sheetThick = .25f;         ///< meia espessura (fração da altura)
    f32 tilt = 0.f;                ///< a lâmina sobe para trás (dy/dz, frações)
    f32 ground = 0.f;              ///< rarefaz com a altura (neblina)
    f32 spreadStart = .5f;         ///< a partir daqui (fração) o topo se abre
    f32 spread = 0.f;              ///< quanto se abre (bigorna, pluma)
    f32 baseY = -1.f;              ///< base plana (fração); < −0,5 = sem base
    f32 baseSoft = .06f;
    f32 topY = .5f;                ///< topo achatado (fração)
    f32 noiseScale = 5.f;          ///< ciclos por unidade da camada
    Vec3 noiseAniso{1.f, 1.f, 1.f};
    f32 erosion = .25f;
    f32 soft = .07f;               ///< largura da borda (pequena = nítida)
    f32 billow = .8f;              ///< 0 = rasgado, 1 = fofo
    f32 wisp = .1f;                ///< fiapos estirados na borda
    f32 cell = 0.f, cellScale = 4.f;
    f32 density = 1.f;
    Vec3 albedo{1.f, 1.f, 1.f};
    f32 towerAffinity = .2f;       ///< quanto "Altura das torres" estica a caixa
    f32 warp = .45f;               ///< ruído grosso no contorno (lóbulos deixam de ser esferas)
    f32 anvil = 0.f;               ///< topo liso (bigorna): a Alta/Ultra quase não corrói ali
    f32 style = 0.f;               ///< 1 = pratos empilhados (lenticular), 2 = espiral (rolo)
};

Preset make(Vec3 dims, f32 lobes, f32 radius, Layout layout) {
    Preset p;
    p.dims = dims; p.lobes = lobes; p.radius = radius; p.layout = layout;
    return p;
}

const Preset& preset(u32 type) {
    static const std::array<Preset, kTypeCount> table = [] {
        std::array<Preset, kTypeCount> t{};
        // --- Baixas -------------------------------------------------------
        { auto& p = t[0] = make({1.f, .62f, .8f}, 8, .22f, Layout::Dome);           // Cúmulo
          p.baseY = -.36f; p.baseSoft = .05f; p.noiseScale = 5.5f; p.erosion = .26f; p.soft = .06f;
          p.billow = .85f; p.wisp = .08f; p.towerAffinity = .6f; }
        { auto& p = t[1] = make({.78f, 1.f, .72f}, 11, .19f, Layout::Tower);        // Cúmulo em torre
          p.baseY = -.42f; p.baseSoft = .05f; p.noiseScale = 5.5f; p.erosion = .25f; p.soft = .06f;
          p.billow = .9f; p.wisp = .06f; p.density = 1.15f; p.towerAffinity = 1.f; }
        { auto& p = t[2] = make({1.6f, .28f, 1.2f}, 4, .26f, Layout::Sheet);        // Estrato
          p.aniso = {.6f, 2.2f, .6f}; p.sheet = 1.f; p.sheetY = -.05f; p.sheetThick = .3f;
          p.noiseScale = 3.5f; p.noiseAniso = {.6f, 1.5f, .6f}; p.erosion = .22f; p.soft = .16f;
          p.billow = .3f; p.wisp = .15f; p.density = .7f; p.warp = .3f; p.albedo = {.92f, .93f, .95f}; }
        { auto& p = t[3] = make({1.6f, .36f, 1.3f}, 12, .17f, Layout::Cells);       // Estratocúmulo
          p.sheet = .55f; p.sheetY = -.1f; p.sheetThick = .22f; p.baseY = -.32f; p.baseSoft = .08f;
          p.noiseScale = 5.f; p.erosion = .3f; p.soft = .08f; p.billow = .7f; p.cell = .35f; p.cellScale = 3.5f;
          p.density = .9f; }
        { auto& p = t[4] = make({1.6f, .5f, 1.3f}, 6, .3f, Layout::Sheet);          // Nimbo-estrato
          p.aniso = {.7f, 1.6f, .7f}; p.sheet = 1.f; p.sheetY = 0.f; p.sheetThick = .36f;
          p.noiseScale = 4.f; p.erosion = .35f; p.soft = .12f; p.billow = .35f; p.wisp = .3f;
          p.density = 1.6f; p.albedo = {.62f, .64f, .68f}; }
        // --- Médias -------------------------------------------------------
        { auto& p = t[5] = make({1.5f, .26f, 1.2f}, 14, .12f, Layout::Patches);     // Altocúmulo
          p.sheet = .15f; p.sheetThick = .15f; p.noiseScale = 7.f; p.erosion = .28f; p.soft = .06f;
          p.billow = .8f; p.cell = .45f; p.cellScale = 6.f; p.density = .85f; }
        { auto& p = t[6] = make({1.6f, .18f, 1.3f}, 3, .3f, Layout::Sheet);         // Altoestrato
          p.aniso = {.5f, 3.f, .5f}; p.sheet = 1.f; p.sheetThick = .3f; p.noiseScale = 3.f;
          p.noiseAniso = {.5f, 1.5f, .5f}; p.erosion = .15f; p.soft = .3f; p.billow = .2f; p.wisp = .2f;
          p.density = .38f; p.albedo = {.95f, .96f, .98f}; p.warp = .2f; }
        { auto& p = t[7] = make({1.3f, .42f, 1.f}, 3, .42f, Layout::Lens);          // Lenticular
          p.aniso = {1.f, 3.2f, 1.25f}; p.noiseScale = 2.5f; p.noiseAniso = {1.f, 2.f, 1.f};
          p.erosion = .08f; p.soft = .035f; p.billow = .15f; p.wisp = 0.f; p.density = 1.1f; p.warp = .1f; p.style = 1.f; }
        // --- Altas --------------------------------------------------------
        { auto& p = t[8] = make({1.6f, .22f, 1.f}, 7, .13f, Layout::Streaks);       // Cirro
          p.aniso = {.18f, 2.f, 1.f}; p.noiseScale = 6.f; p.noiseAniso = {.18f, 2.5f, 1.6f};
          p.erosion = .42f; p.soft = .22f; p.billow = 0.f; p.wisp = .8f; p.density = .32f; p.warp = .3f; }
        { auto& p = t[9] = make({1.6f, .14f, 1.3f}, 2, .35f, Layout::Sheet);        // Cirro-estrato
          p.aniso = {.4f, 3.f, .4f}; p.sheet = .9f; p.sheetThick = .32f; p.noiseScale = 3.f;
          p.noiseAniso = {.3f, 1.2f, .6f}; p.erosion = .18f; p.soft = .35f; p.billow = 0.f; p.wisp = .4f;
          p.density = .16f; p.warp = .2f; }
        { auto& p = t[10] = make({1.5f, .16f, 1.2f}, 8, .14f, Layout::Patches);     // Cirro-cúmulo
          p.sheet = .45f; p.sheetThick = .3f; p.cell = .75f; p.cellScale = 14.f; p.noiseScale = 11.f;
          p.erosion = .3f; p.soft = .08f; p.billow = .7f; p.density = .7f; p.warp = .3f; }
        // --- Tempestade ---------------------------------------------------
        { auto& p = t[11] = make({1.05f, 1.f, .95f}, 14, .2f, Layout::Anvil);       // Cúmulo-nimbo com bigorna
          p.spreadStart = .18f; p.spread = 2.4f; p.topY = .42f; p.baseY = -.44f; p.baseSoft = .05f;
          p.noiseScale = 5.f; p.erosion = .25f; p.soft = .07f; p.billow = .85f; p.wisp = .12f;
          p.density = 1.5f; p.albedo = {.9f, .91f, .94f}; p.towerAffinity = 1.f;
          // A bigorna: uma lâmina larga e lisa no topo (fiapos só na borda).
          p.sheet = .9f; p.sheetY = .33f; p.sheetThick = .08f; p.anvil = 1.f; }
        { auto& p = t[12] = make({1.5f, .5f, 1.2f}, 14, .12f, Layout::Pouches);     // Mammatus
          p.sheet = 1.f; p.sheetY = .18f; p.sheetThick = .22f; p.noiseScale = 4.f; p.erosion = .12f;
          p.soft = .06f; p.billow = .9f; p.wisp = 0.f; p.density = 1.2f; p.albedo = {.86f, .84f, .86f}; }
        { auto& p = t[13] = make({1.6f, .5f, .9f}, 8, .18f, Layout::Wedge);         // Nuvem prateleira
          p.aniso = {.45f, 1.f, 1.f}; p.sheet = .9f; p.sheetY = .05f; p.sheetThick = .2f; p.tilt = .35f;
          p.noiseScale = 4.5f; p.noiseAniso = {.4f, 1.f, 1.f}; p.erosion = .2f; p.soft = .07f;
          p.billow = .6f; p.density = 1.4f; p.albedo = {.72f, .74f, .78f}; }
        { auto& p = t[14] = make({1.7f, .38f, .45f}, 6, .3f, Layout::Tube);         // Nuvem rolo
          p.aniso = {.35f, 1.f, 1.f}; p.noiseScale = 4.f; p.noiseAniso = {.35f, 1.f, 1.f};
          p.erosion = .15f; p.soft = .05f; p.billow = .6f; p.wisp = .05f; p.density = 1.2f; p.warp = .25f;
          p.albedo = {.85f, .87f, .9f}; p.style = 2.f; }
        // --- Rasteiras ----------------------------------------------------
        { auto& p = t[15] = make({1.7f, .45f, 1.3f}, 7, .26f, Layout::Ground);      // Banco de neblina
          p.aniso = {.6f, 1.3f, .6f}; p.sheet = .8f; p.sheetY = -.32f; p.sheetThick = .25f; p.ground = 1.2f;
          p.noiseScale = 3.5f; p.noiseAniso = {.6f, 1.2f, .6f}; p.erosion = .25f; p.soft = .22f;
          p.billow = .5f; p.wisp = .2f; p.density = .55f; p.albedo = {.95f, .96f, .97f}; }
        { auto& p = t[16] = make({1.7f, .35f, 1.3f}, 4, .3f, Layout::Ground);       // Névoa
          p.aniso = {.5f, 1.6f, .5f}; p.sheet = .7f; p.sheetY = -.3f; p.sheetThick = .3f; p.ground = 1.6f;
          p.noiseScale = 2.5f; p.erosion = .3f; p.soft = .4f; p.billow = .2f; p.wisp = .3f;
          p.density = .18f; p.albedo = {.97f, .98f, 1.f}; }
        { auto& p = t[17] = make({.6f, 1.f, .6f}, 9, .14f, Layout::Plume);          // Fumaça
          p.spreadStart = -.5f; p.spread = 1.6f; p.noiseScale = 5.5f; p.erosion = .38f; p.soft = .16f;
          p.billow = .45f; p.wisp = .4f; p.density = .7f; p.albedo = {.55f, .55f, .56f}; p.towerAffinity = 1.f; }
        { auto& p = t[18] = make({1.6f, .42f, 1.f}, 8, .2f, Layout::Ground);        // Poeira
          p.sheet = .7f; p.sheetY = -.3f; p.sheetThick = .26f; p.ground = 1.f; p.noiseScale = 4.5f;
          p.erosion = .2f; p.soft = .2f; p.billow = .6f; p.wisp = .25f; p.density = .75f;
          p.albedo = {.78f, .62f, .45f}; }
        { auto& p = t[19] = make({1.1f, .85f, .9f}, 12, .17f, Layout::Plume);       // Cinzas
          p.spreadStart = -.3f; p.spread = 1.2f; p.noiseScale = 5.f; p.erosion = .3f; p.soft = .1f;
          p.billow = .75f; p.wisp = .2f; p.density = 1.3f; p.albedo = {.32f, .31f, .31f}; p.towerAffinity = .8f; }
        return t;
    }();
    return table[std::min(type, kTypeCount - 1)];
}

Vec3 lerp3(Vec3 a, Vec3 b, f32 t) { return Vec3{lerpf(a.x, b.x, t), lerpf(a.y, b.y, t), lerpf(a.z, b.z, t)}; }
Vec3 mul3(Vec3 a, Vec3 b) { return Vec3{a.x * b.x, a.y * b.y, a.z * b.z}; }

Preset blend_presets(const Preset& a, const Preset& b, f32 t) {
    if (t <= 0.f) return a;
    if (t >= 1.f) return b;
    Preset p = t < .5f ? a : b;   // a regra dos lóbulos fica com o tipo dominante
    p.dims = lerp3(a.dims, b.dims, t);
    p.lobes = lerpf(a.lobes, b.lobes, t);
    p.radius = lerpf(a.radius, b.radius, t);
    p.aniso = lerp3(a.aniso, b.aniso, t);
    p.sheet = lerpf(a.sheet, b.sheet, t);
    p.sheetY = lerpf(a.sheetY, b.sheetY, t);
    p.sheetThick = lerpf(a.sheetThick, b.sheetThick, t);
    p.tilt = lerpf(a.tilt, b.tilt, t);
    p.ground = lerpf(a.ground, b.ground, t);
    p.spreadStart = lerpf(a.spreadStart, b.spreadStart, t);
    p.spread = lerpf(a.spread, b.spread, t);
    // Base: quem não tem base "tem" uma bem embaixo e macia.
    const f32 baseA = a.baseY < -.5f ? -.62f : a.baseY, baseB = b.baseY < -.5f ? -.62f : b.baseY;
    p.baseY = lerpf(baseA, baseB, t);
    p.baseSoft = lerpf(a.baseY < -.5f ? .3f : a.baseSoft, b.baseY < -.5f ? .3f : b.baseSoft, t);
    p.topY = lerpf(a.topY, b.topY, t);
    p.noiseScale = std::exp(lerpf(std::log(a.noiseScale), std::log(b.noiseScale), t));
    p.noiseAniso = lerp3(a.noiseAniso, b.noiseAniso, t);
    p.erosion = lerpf(a.erosion, b.erosion, t);
    p.soft = lerpf(a.soft, b.soft, t);
    p.billow = lerpf(a.billow, b.billow, t);
    p.wisp = lerpf(a.wisp, b.wisp, t);
    p.cell = lerpf(a.cell, b.cell, t);
    p.cellScale = lerpf(a.cellScale, b.cellScale, t);
    p.density = lerpf(a.density, b.density, t);
    p.warp = lerpf(a.warp, b.warp, t);
    p.anvil = lerpf(a.anvil, b.anvil, t);
    p.albedo = lerp3(a.albedo, b.albedo, t);
    p.towerAffinity = lerpf(a.towerAffinity, b.towerAffinity, t);
    return p;
}

// Gerador determinístico (a mesma semente dá a mesma nuvem em qualquer aparelho).
struct Rng {
    u32 s;
    explicit Rng(u32 seed) : s(seed * 747796405u + 2891336453u) { next(); }
    u32 next() {
        s = s * 747796405u + 2891336453u;
        u32 w = ((s >> ((s >> 28u) + 4u)) ^ s) * 277803737u;
        return (w >> 22u) ^ w;
    }
    f32 uni() { return static_cast<f32>(next() >> 8) * (1.f / 16777216.f); }
    f32 range(f32 lo, f32 hi) { return lo + (hi - lo) * uni(); }
};

u32 mix_seed(u32 a, u32 b) {
    u32 h = a * 0x9E3779B1u ^ (b + 0x7F4A7C15u + (a << 6) + (a >> 2));
    h ^= h >> 16; h *= 0x85EBCA6Bu; h ^= h >> 13; h *= 0xC2B2AE35u; h ^= h >> 16;
    return h;
}

struct Lobe { Vec3 c{}; f32 r = 0.f; };

/// Os lóbulos de um tipo para uma semente (espaço do ruído, dentro da caixa).
std::vector<Lobe> layout_lobes(const Preset& p, Vec3 dims, u32 count, f32 sizeMul, f32 tower, u32 seed) {
    Rng rng(mix_seed(seed, 0xC10Du));
    std::vector<Lobe> out;
    out.reserve(count);
    const f32 W = dims.x, H = dims.y, D = dims.z;
    const f32 bottom = -.5f * H;
    const f32 base = p.radius * sizeMul;
    const f32 sheetC = p.sheetY * H, sheetT = p.sheetThick * H;
    const u32 n = std::max(1u, count);
    for (u32 i = 0; i < n; ++i) {
        const f32 t = n > 1 ? static_cast<f32>(i) / static_cast<f32>(n - 1) : 0.f;
        Lobe l;
        f32 r = base * rng.range(.75f, 1.12f);
        switch (p.layout) {
            case Layout::Dome: {
                // O maior no meio; os outros em volta, mais baixos e menores.
                const f32 d = i == 0 ? 0.f : rng.range(.25f, .95f);
                const f32 a = rng.range(0.f, kTau);
                r *= i == 0 ? 1.25f : 1.f - .3f * d;
                l.c = Vec3{std::cos(a) * d * .5f * W, 0.f, std::sin(a) * d * .5f * D * .8f};
                l.c.y = bottom + .12f * H + r * rng.range(.6f, .9f) + (1.f - d) * .22f * H * tower;
                break;
            }
            case Layout::Tower: {
                if (i < 3) {   // base larga
                    l.c = Vec3{(static_cast<f32>(i) - 1.f) * .28f * W + rng.range(-.04f, .04f) * W,
                               bottom + .1f * H + r * .7f, rng.range(-.15f, .15f) * D};
                    r *= 1.1f;
                } else {
                    const f32 u = static_cast<f32>(i - 3) / std::max(1.f, static_cast<f32>(n - 4));
                    r *= 1.f - .22f * u;
                    l.c = Vec3{rng.range(-.16f, .16f) * W * (1.f - .4f * u), bottom + .1f * H + r + u * (H * .82f - 2.f * r) * std::min(1.f, tower),
                               rng.range(-.14f, .14f) * D};
                }
                break;
            }
            case Layout::Cells: {
                const u32 side = static_cast<u32>(std::ceil(std::sqrt(static_cast<f32>(n))));
                const f32 gx = (static_cast<f32>(i % side) + .5f) / static_cast<f32>(side) - .5f;
                const f32 gz = (static_cast<f32>(i / side) + .5f) / static_cast<f32>(side) - .5f;
                l.c = Vec3{(gx + rng.range(-.12f, .12f) / static_cast<f32>(side)) * .86f * W,
                           sheetC + rng.range(-.25f, .3f) * sheetT,
                           (gz + rng.range(-.12f, .12f) / static_cast<f32>(side)) * .86f * D};
                break;
            }
            case Layout::Patches: {
                l.c = Vec3{rng.range(-.42f, .42f) * W, sheetC + rng.range(-.2f, .25f) * H, rng.range(-.42f, .42f) * D};
                r *= rng.range(.8f, 1.2f);
                break;
            }
            case Layout::Sheet:
            case Layout::Ground: {
                const f32 top = p.layout == Layout::Ground ? bottom + r * .55f : sheetC + sheetT * .55f;
                l.c = Vec3{rng.range(-.4f, .4f) * W, top + rng.range(-.05f, .05f) * H, rng.range(-.4f, .4f) * D};
                break;
            }
            case Layout::Lens: {
                // Pilha de "pratos": o do meio maior.
                const f32 k = static_cast<f32>(i) - .5f * static_cast<f32>(n - 1);
                r *= 1.f - .28f * std::abs(k) / std::max(1.f, .5f * static_cast<f32>(n));
                l.c = Vec3{rng.range(-.06f, .06f) * W, k * .2f * H, rng.range(-.05f, .05f) * D};
                break;
            }
            case Layout::Streaks: {
                l.c = Vec3{rng.range(-.3f, .3f) * W, rng.range(-.25f, .25f) * H, rng.range(-.4f, .4f) * D};
                break;
            }
            case Layout::Anvil: {
                if (i + 3 >= n && n > 4) {   // o topo largo
                    const f32 k = static_cast<f32>(i + 3 - n) - 1.f;
                    r *= 1.15f;
                    l.c = Vec3{k * .2f * W + rng.range(-.04f, .04f) * W, p.topY * H - r * .55f, rng.range(-.1f, .1f) * D};
                } else if (i < 3) {
                    l.c = Vec3{(static_cast<f32>(i) - 1.f) * .22f * W, bottom + .08f * H + r * .7f, rng.range(-.14f, .14f) * D};
                } else {
                    const f32 u = static_cast<f32>(i - 3) / std::max(1.f, static_cast<f32>(n - 7));
                    l.c = Vec3{rng.range(-.12f, .12f) * W, bottom + .1f * H + r + std::min(1.f, u) * (p.topY * H - bottom - .3f * H) * std::min(1.f, tower),
                               rng.range(-.12f, .12f) * D};
                }
                break;
            }
            case Layout::Pouches: {
                const u32 side = static_cast<u32>(std::ceil(std::sqrt(static_cast<f32>(n))));
                const f32 gx = (static_cast<f32>(i % side) + .5f) / static_cast<f32>(side) - .5f;
                const f32 gz = (static_cast<f32>(i / side) + .5f) / static_cast<f32>(side) - .5f;
                l.c = Vec3{(gx + rng.range(-.1f, .1f) / static_cast<f32>(side)) * .84f * W,
                           sheetC - sheetT - r * .35f, (gz + rng.range(-.1f, .1f) / static_cast<f32>(side)) * .84f * D};
                r *= rng.range(.9f, 1.15f);
                break;
            }
            case Layout::Wedge: {
                const f32 x = n > 1 ? t - .5f : 0.f;
                l.c = Vec3{x * .82f * W + rng.range(-.03f, .03f) * W, bottom + r * 1.05f + rng.range(0.f, .12f) * H,
                           .5f * D - r * 1.1f};
                break;
            }
            case Layout::Tube: {
                const f32 x = n > 1 ? t - .5f : 0.f;
                l.c = Vec3{x * .7f * W, rng.range(-.04f, .04f) * H, rng.range(-.04f, .04f) * D};
                break;
            }
            case Layout::Plume: {
                r *= .55f + .9f * t;
                l.c = Vec3{rng.range(-.08f, .08f) * W * (.3f + t), bottom + r * .8f + t * (H * .9f - 2.f * r) * std::min(1.f, tower),
                           rng.range(-.08f, .08f) * D * (.3f + t)};
                break;
            }
        }
        // Cabe na caixa (com margem): a borda da caixa nunca corta um lóbulo.
        const Vec3 ext{.5f * W * .94f, .5f * H * .94f, .5f * D * .94f};
        const Vec3 reach{r / std::max(.05f, p.aniso.x), r / std::max(.05f, p.aniso.y), r / std::max(.05f, p.aniso.z)};
        const f32 fit = std::min({1.f, ext.x / std::max(1e-4f, reach.x), ext.y / std::max(1e-4f, reach.y),
                                  ext.z / std::max(1e-4f, reach.z)});
        r *= fit;
        const Vec3 room{ext.x - r / std::max(.05f, p.aniso.x), ext.y - r / std::max(.05f, p.aniso.y),
                        ext.z - r / std::max(.05f, p.aniso.z)};
        l.c = Vec3{std::clamp(l.c.x, -room.x, room.x), std::clamp(l.c.y, -room.y, room.y), std::clamp(l.c.z, -room.z, room.z)};
        l.r = std::max(0.f, r);
        out.push_back(l);
    }
    return out;
}

Vec3 seed_offset(u32 seed) {
    Rng rng(mix_seed(seed, 0x5EEDu));
    return Vec3{rng.range(0.f, 173.f), rng.range(0.f, 173.f), rng.range(0.f, 173.f)};
}

f32 sat(f32 v) { return std::clamp(v, 0.f, 1.f); }

struct One {
    u32 type = 0, blendType = 0;
    f32 blend = 0.f;
    u32 seed = 1, morphSeed = 2;
    Vec3 boxScale{1.f, 1.f, 1.f};   ///< tamanho relativo (banco)
};

void pack(const Settings& s, const One& one, const Budget& budget, Draw& d) {
    const Preset& pa = preset(one.type);
    const Preset& pb = preset(one.blendType);
    const f32 bt = one.blendType == one.type ? 0.f : sat(one.blend);
    const Preset p = blend_presets(pa, pb, bt);
    const f32 tower = std::max(0.f, s.tower);
    Vec3 dims = mul3(p.dims, Vec3{s.width, s.height, s.depth});
    dims.y *= lerpf(1.f, std::clamp(tower, .35f, 2.5f), p.towerAffinity);
    dims = mul3(dims, one.boxScale);
    dims = Vec3{std::max(.02f, dims.x), std::max(.02f, dims.y), std::max(.02f, dims.z)};
    d.local = Mat4::scale(dims);

    // Lóbulos: tipo A e tipo B, cada um entre a semente e a de destino.
    const u32 nA = static_cast<u32>(std::clamp(std::lround(pa.lobes * s.lobeCount), 1l, static_cast<long>(kMaxLobes)));
    const u32 nB = static_cast<u32>(std::clamp(std::lround(pb.lobes * s.lobeCount), 1l, static_cast<long>(kMaxLobes)));
    const u32 n = bt > 0.f ? std::max(nA, nB) : nA;
    auto lobes_of = [&](const Preset& pr, u32 count) {
        auto a = layout_lobes(pr, dims, count, s.lobeSize, tower, one.seed);
        if (s.morph > 0.f) {
            const auto b = layout_lobes(pr, dims, count, s.lobeSize, tower, one.morphSeed);
            for (u32 i = 0; i < count; ++i) { a[i].c = lerp3(a[i].c, b[i].c, s.morph); a[i].r = lerpf(a[i].r, b[i].r, s.morph); }
        }
        return a;
    };
    std::vector<Lobe> la = lobes_of(pa, nA), lb;
    if (bt > 0.f) lb = lobes_of(pb, nB);
    // Movimento lento dos lóbulos (ondular): periódico no ciclo quando há loop.
    const f32 L = std::max(.5f, s.loopLength);
    const f64 tEff = s.loop ? std::fmod(std::max(0.0, s.seconds), static_cast<f64>(L)) : s.seconds;
    const f32 t = static_cast<f32>(tEff);
    Rng wob(mix_seed(one.seed, 0xB111u));
    for (u32 i = 0; i < n; ++i) {
        Lobe l;
        if (bt > 0.f) {
            // O lóbulo que só um dos tipos tem nasce (raio 0) onde o outro o põe.
            const Lobe a = i < nA ? la[i] : Lobe{lb[i].c, 0.f};
            const Lobe b = i < nB ? lb[i] : Lobe{la[i].c, 0.f};
            l.c = lerp3(a.c, b.c, bt);
            l.r = lerpf(a.r, b.r, bt);
        } else {
            l = la[i];
        }
        const f32 w0 = s.loop ? kTau * static_cast<f32>(1 + (wob.next() & 1u)) / L : kTau * wob.range(.05f, .13f);
        const f32 w1 = s.loop ? kTau * static_cast<f32>(1 + (wob.next() & 1u)) / L : kTau * wob.range(.05f, .13f);
        const f32 ph0 = wob.range(0.f, kTau), ph1 = wob.range(0.f, kTau);
        const f32 amp = s.billow * .045f * l.r / std::max(.05f, p.radius);
        l.c = l.c + Vec3{std::sin(w0 * t + ph0), .6f * std::sin(w1 * t + ph1), std::cos(w0 * t + ph1)} * amp;
        d.data[kLobeBase + i] = Vec4{l.c.x, l.c.y, l.c.z, l.r};
    }
    for (u32 i = n; i < kMaxLobes; ++i) d.data[kLobeBase + i] = Vec4{0.f, 0.f, 0.f, 0.f};

    // Forma.
    const f32 roundness = std::clamp(s.roundness, -1.f, 1.f);
    const f32 edge = std::clamp(s.edge, -1.f, 1.f);
    const f32 billowMix = sat(p.billow + .6f * roundness);
    const f32 smoothK = .05f + .1f * sat(.5f + .5f * roundness);
    f32 erosionAmp = (p.erosion + .4f * sat(s.erode)) * (1.f - .35f * std::max(0.f, roundness));
    const f32 soft = std::clamp(p.soft * std::exp2(1.6f * edge), .012f, .6f);
    const f32 tear = sat(s.tear);
    const f32 wisp = sat(p.wisp + .6f * std::max(0.f, edge) + .6f * tear);
    f32 baseY = p.baseY < -.5f ? -1e3f : p.baseY * dims.y;
    f32 baseSoft = std::max(.01f, p.baseSoft * dims.y);
    const f32 base = std::clamp(s.base, -1.f, 1.f);
    if (base > 0.f && baseY < -1e2f) { baseY = -.4f * dims.y; baseSoft = .3f * dims.y; }
    if (baseY > -1e2f) baseSoft = std::max(.006f, baseSoft * std::exp2(-2.f * base));
    erosionAmp = std::max(0.f, erosionAmp);

    const f32 wr = s.windDir * kDeg2Rad;
    const Vec3 wind{std::cos(wr), 0.f, std::sin(wr)};
    // Movimento do ruído: deriva (o vento leva o detalhe), ondular (o detalhe
    // fino ferve noutra direção) e rasgar (os fiapos correm mais rápido).
    const f32 driftSpeed = .25f * sat(s.drift);
    const f32 billowSpeed = .12f * sat(s.billow);
    auto flows = [&](f32 tt, Vec3& a, Vec3& b) {
        a = wind * (driftSpeed * tt);
        b = wind * (driftSpeed * 1.6f * tt + tear * .3f * tt) + Vec3{-.37f, .52f, .77f} * (billowSpeed * tt);
    };
    Vec3 fa, fb, pa0, pb0;
    flows(t, fa, fb);
    flows(t - L, pa0, pb0);
    const f32 loopW = s.loop ? sat(t / L) : -1.f;

    const Vec3 off = lerp3(seed_offset(one.seed), seed_offset(one.morphSeed), sat(s.morph));
    const f32 carve = sat(s.carve) * .35f;
    d.data[0] = Vec4{dims.x, dims.y, dims.z, static_cast<f32>(n)};
    d.data[1] = Vec4{p.aniso.x, p.aniso.y, p.aniso.z, smoothK};
    d.data[2] = Vec4{p.sheet, p.sheetY * dims.y, std::max(.005f, p.sheetThick * dims.y), p.tilt * dims.y / std::max(.02f, dims.z)};
    d.data[3] = Vec4{p.ground, p.spreadStart * dims.y, p.spread, baseY};
    d.data[4] = Vec4{baseSoft, p.topY * dims.y, erosionAmp, soft};
    d.data[5] = Vec4{p.noiseScale, wisp, billowMix, carve};
    d.data[6] = Vec4{p.noiseAniso.x, p.noiseAniso.y, p.noiseAniso.z, p.cell};
    d.data[7] = Vec4{off.x, off.y, off.z, p.cellScale};
    d.data[8] = Vec4{wind.x, wind.z, tear, tear * .35f * dims.y};
    d.data[9] = Vec4{fa.x, fa.y, fa.z, loopW};
    d.data[10] = Vec4{fb.x, fb.y, fb.z, p.density};
    d.data[11] = Vec4{pa0.x, pa0.y, pa0.z, p.anvil};
    d.data[12] = Vec4{pb0.x, pb0.y, pb0.z, p.style};
    d.data[13] = Vec4{p.albedo.x, p.albedo.y, p.albedo.z, std::max(0.f, s.sun)};
    d.data[14] = Vec4{s.litTint.x, s.litTint.y, s.litTint.z, std::max(0.f, s.rim)};
    d.data[15] = Vec4{s.shadeTint.x, s.shadeTint.y, s.shadeTint.z, std::max(0.f, s.scatter)};
    // Contorno grosso: menos com "Arredondamento" alto, mais com "Erosão".
    const f32 warp = std::max(0.f, p.warp * (1.f - .6f * std::max(0.f, roundness)) + .25f * sat(s.erode));
    d.data[16] = Vec4{std::max(0.f, s.underside), std::max(0.f, s.shadow), std::max(0.f, s.ambient), warp};
    d.head = Vec4{1.f, static_cast<f32>(budget.steps), static_cast<f32>(budget.lightSteps), static_cast<f32>(budget.octaves)};
}

} // namespace

u32 type_group(u32 type) noexcept {
    if (type <= 4) return 0;
    if (type <= 7) return 1;
    if (type <= 10) return 2;
    if (type <= 14) return 3;
    return 4;
}

const char* type_key(u32 type) noexcept {
    static constexpr const char* keys[kTypeCount] = {
        "cumulus", "towering_cumulus", "stratus", "stratocumulus", "nimbostratus",
        "altocumulus", "altostratus", "lenticular",
        "cirrus", "cirrostratus", "cirrocumulus",
        "cumulonimbus", "mammatus", "shelf", "roll",
        "fog_bank", "mist", "smoke", "dust", "ash"};
    return type < kTypeCount ? keys[type] : nullptr;
}

Budget quality_budget(u32 level) noexcept {
    static constexpr Budget table[kQualityCount] = {{28, 2, 2}, {44, 3, 3}, {64, 4, 4}, {96, 6, 5}};
    return table[std::min(level, kQualityCount - 1)];
}

f32 quality_cost(u32 level) noexcept {
    const Budget b = quality_budget(level);
    // Cada passo: o ruído fino (oitavas) + a sombra (passos de luz × 2 oitavas).
    // Alta/Ultra somam o Perlin-Worley e o Worley fino (27 células ≈ 3,4 ruídos
    // de valor cada); Baixa e Média ficam no custo de antes (celular).
    const f32 hq = b.octaves >= 4 ? 9.f + (b.octaves >= 5 ? 3.5f : 0.f) : 0.f;
    return static_cast<f32>(b.steps) * (static_cast<f32>(b.octaves + b.lightSteps * std::min(2u, b.octaves)) + hq);
}

void declare_parameters(ParameterRegistry& p) {
    static const char* const types[kTypeCount] = {
        "Cúmulo", "Cúmulo em torre", "Estrato", "Estratocúmulo", "Nimbo-estrato",
        "Altocúmulo", "Altoestrato", "Lenticular",
        "Cirro", "Cirro-estrato", "Cirro-cúmulo",
        "Cúmulo-nimbo com bigorna", "Mammatus", "Nuvem prateleira", "Nuvem rolo",
        "Banco de neblina", "Névoa", "Fumaça", "Poeira", "Cinzas"};
    static const char* const levels[kQualityCount] = {"Baixa", "Média", "Alta", "Ultra"};
    constexpr u16 pct = kParamAnimatable | kParamPercent;
    p.add_enum("type", "Tipo", types, kTypeCount, 0);
    p.add_int("seed", "Semente", 1, 0, 99999);
    p.add_enum("blend_type", "Misturar com", types, kTypeCount, 0);
    p.add_float("blend", "Mistura", 0.f, 0.f, 100.f, pct, "%");
    p.add_int("morph_seed", "Semente de destino", 2, 0, 99999);
    p.add_float("morph", "Transformar", 0.f, 0.f, 100.f, pct, "%");
    p.add_bool("bank", "Banco de nuvens", false);
    p.add_int("bank_count", "Nuvens no banco", 5, 2, 8);
    p.add_float("bank_area", "Largura do banco", 300.f, 100.f, 800.f, pct, "%");
    p.add_float("bank_depth", "Profundidade do banco", 120.f, 20.f, 400.f, pct, "%");
    p.add_float("bank_variety", "Variedade", 60.f, 0.f, 100.f, pct, "%");
    p.add_float("lobe_size", "Tamanho dos lóbulos", 100.f, 40.f, 250.f, pct, "%");
    p.add_float("lobe_count", "Quantidade de lóbulos", 100.f, 25.f, 200.f, pct, "%");
    p.add_float("roundness", "Arredondamento", 0.f, -100.f, 100.f, pct, "%");
    p.add_float("edge", "Borda: nítida ou com fiapos", 0.f, -100.f, 100.f, pct, "%");
    p.add_float("tower", "Altura das torres", 100.f, 0.f, 250.f, pct, "%");
    p.add_float("base", "Base plana", 0.f, -100.f, 100.f, pct, "%");
    p.add_float("width", "Largura", 100.f, 20.f, 600.f, pct, "%");
    p.add_float("height", "Altura", 100.f, 20.f, 600.f, pct, "%");
    p.add_float("depth", "Profundidade", 100.f, 20.f, 600.f, pct, "%");
    p.add_float("erode", "Erosão", 0.f, 0.f, 100.f, pct, "%");
    p.add_float("carve", "Vales entre lóbulos", 0.f, 0.f, 100.f, pct, "%");
    p.add_float("sun", "Força do sol", 100.f, 0.f, 300.f, pct, "%");
    p.add_float("rim", "Borda prateada", 100.f, 0.f, 300.f, pct, "%");
    p.add_float("scatter", "Luz nas bordas finas", 100.f, 0.f, 300.f, pct, "%");
    p.add_float("underside", "Base escura", 100.f, 0.f, 200.f, pct, "%");
    p.add_float("shadow", "Sombra interna", 100.f, 0.f, 200.f, pct, "%");
    p.add_color("lit_tint", "Cor do lado iluminado", Vec4{1.f, 1.f, 1.f, 1.f});
    p.add_color("shade_tint", "Cor do lado na sombra", Vec4{1.f, 1.f, 1.f, 1.f});
    p.add_float("ambient", "Luz do céu", 100.f, 0.f, 300.f, pct, "%");
    p.add_float("drift", "Deriva", 0.f, 0.f, 100.f, pct, "%");
    p.add_angle("wind_dir", "Direção do vento", 0.f, -360.f, 360.f);
    p.add_float("billow", "Ondular", 0.f, 0.f, 100.f, pct, "%");
    p.add_float("tear", "Vento rasga fiapos", 0.f, 0.f, 100.f, pct, "%");
    p.add_bool("loop", "Repetir sem emenda", false);
    p.add_float("loop_length", "Duração do ciclo", 6.f, 1.f, 60.f, kParamNone, "s");
    p.add_enum("quality", "Qualidade", levels, kQualityCount, 2);
    p.add_enum("edit_quality", "Qualidade na edição", levels, kQualityCount, 0);
    p.set_enabled_by(kLoopLength, kLoop, 1);
    p.add_section_range("type", "Tipo", kType, kMorph);
    p.add_section_range("bank", "Banco de nuvens", kBankCount, kBankVariety, kBank, false);
    p.add_section_range("shape", "Forma", kLobeSize, kCarve);
    p.add_section_range("light", "Luz", kSun, kAmbient);
    p.add_section_range("motion", "Movimento", kDrift, kLoopLength, kInvalidIndex, false);
    p.add_section_range("realism", "Realismo", kQuality, kEditQuality);
    p.set_tip(kSeed, "Cada número dá outra nuvem do mesmo tipo.");
    p.set_tip(kEditQuality, "A prévia usa esta qualidade; o export usa a Qualidade acima.");
}

const ParameterRegistry& parameters() {
    static const ParameterRegistry registry = [] {
        ParameterRegistry r;
        declare_parameters(r);
        return r;
    }();
    return registry;
}

std::shared_ptr<const Settings> evaluate(const Layer& layer, f64 localFrame, f64 fps) {
    const EffectTypeId type = effect_type_id(kEffectKey);
    const EffectInstance* effect = nullptr;
    for (const auto& e : layer.effects) if (e.enabled && e.type == type) { effect = &e; break; }
    if (!effect) return nullptr;
    const ParameterRegistry& reg = parameters();
    auto value = [&](u32 i) -> ParamValue {
        const ParamSpec& spec = reg.at(i);
        if (i >= effect->params.size()) return spec.defaultValue;
        return evaluate_param_f(layer.tracks, *effect, i, spec, localFrame);
    };
    auto num = [&](u32 i, f32 lo, f32 hi) {
        const f32 v = value(i).as_float();
        const f32 def = reg.at(i).defaultValue.as_float();
        return std::isfinite(v) ? std::clamp(v, lo, hi) : def;
    };
    auto pct = [&](u32 i, f32 lo, f32 hi) { return num(i, lo, hi) * .01f; };
    auto color = [&](u32 i) {
        const Vec4 c = value(i).as_color();
        auto ok = [](f32 v) { return std::isfinite(v) ? std::clamp(v, 0.f, 4.f) : 1.f; };
        return Vec3{ok(c.x), ok(c.y), ok(c.z)};
    };
    auto settings = std::make_shared<Settings>();
    Settings& s = *settings;
    s.type = std::min(value(kType).as_enum(), kTypeCount - 1);
    s.seed = static_cast<u32>(num(kSeed, 0.f, 99999.f) + .5f);
    s.blendType = std::min(value(kBlendType).as_enum(), kTypeCount - 1);
    s.blend = pct(kBlend, 0.f, 100.f);
    s.morphSeed = static_cast<u32>(num(kMorphSeed, 0.f, 99999.f) + .5f);
    s.morph = pct(kMorph, 0.f, 100.f);
    s.bank = value(kBank).as_bool();
    s.bankCount = static_cast<u32>(num(kBankCount, 2.f, 8.f) + .5f);
    s.bankArea = pct(kBankArea, 100.f, 800.f);
    s.bankDepth = pct(kBankDepth, 20.f, 400.f);
    s.bankVariety = pct(kBankVariety, 0.f, 100.f);
    s.lobeSize = pct(kLobeSize, 40.f, 250.f);
    s.lobeCount = pct(kLobeCount, 25.f, 200.f);
    s.roundness = pct(kRoundness, -100.f, 100.f);
    s.edge = pct(kEdge, -100.f, 100.f);
    s.tower = pct(kTower, 0.f, 250.f);
    s.base = pct(kBase, -100.f, 100.f);
    s.width = pct(kWidth, 20.f, 600.f);
    s.height = pct(kHeight, 20.f, 600.f);
    s.depth = pct(kDepth, 20.f, 600.f);
    s.erode = pct(kErode, 0.f, 100.f);
    s.carve = pct(kCarve, 0.f, 100.f);
    s.sun = pct(kSun, 0.f, 300.f);
    s.rim = pct(kRim, 0.f, 300.f);
    s.scatter = pct(kScatter, 0.f, 300.f);
    s.underside = pct(kUnderside, 0.f, 200.f);
    s.shadow = pct(kShadow, 0.f, 200.f);
    s.litTint = color(kLitTint);
    s.shadeTint = color(kShadeTint);
    s.ambient = pct(kAmbient, 0.f, 300.f);
    s.drift = pct(kDrift, 0.f, 100.f);
    const f32 wind = value(kWindDir).as_float();
    s.windDir = std::isfinite(wind) ? std::fmod(wind, 360.f) : 0.f;
    s.billow = pct(kBillow, 0.f, 100.f);
    s.tear = pct(kTear, 0.f, 100.f);
    s.loop = value(kLoop).as_bool();
    s.loopLength = num(kLoopLength, 1.f, 60.f);
    s.quality = std::min(value(kQuality).as_enum(), kQualityCount - 1);
    s.editQuality = std::min(value(kEditQuality).as_enum(), kQualityCount - 1);
    s.seconds = fps > 0.0 ? localFrame / fps : localFrame / 30.0;
    return settings;
}

void build_draws(const Settings& s, bool exportQuality, std::vector<Draw>& out) {
    out.clear();
    const u32 level = exportQuality ? s.quality : std::min(s.editQuality, s.quality);
    const Budget budget = quality_budget(level);
    if (!s.bank) {
        One one;
        one.type = s.type; one.blendType = s.blendType; one.blend = s.blend;
        one.seed = s.seed; one.morphSeed = s.morphSeed;
        Draw d;
        pack(s, one, budget, d);
        d.center = Vec3{};
        out.push_back(d);
        return;
    }
    // BANCO: uma área (largura × profundidade da nuvem base) cheia de
    // sub-nuvens. Tipos vizinhos do mesmo grupo entram com a variedade; as
    // bases ficam na mesma altura (como no céu), tamanhos e fundos variam.
    const u32 count = std::clamp(s.bankCount, 2u, 8u);
    const Preset& main = preset(s.type);
    const Vec3 area = mul3(Vec3{main.dims.x * s.bankArea, main.dims.y, main.dims.z * s.bankDepth},
                           Vec3{s.width, s.height, s.depth});
    Rng rng(mix_seed(s.seed, 0xBA4Du));
    const u32 group = type_group(s.type);
    std::vector<u32> sameGroup;
    for (u32 t = 0; t < kTypeCount; ++t) if (type_group(t) == group) sameGroup.push_back(t);
    out.reserve(count);
    for (u32 k = 0; k < count; ++k) {
        One one;
        one.type = s.type;
        if (s.blend > 0.f && rng.uni() < s.blend) one.type = s.blendType;
        if (rng.uni() < s.bankVariety * .55f) one.type = sameGroup[rng.next() % sameGroup.size()];
        one.blendType = s.blendType;
        one.blend = one.type == s.type ? s.blend : 0.f;
        one.seed = mix_seed(s.seed, k + 1u) % 99999u;
        one.morphSeed = mix_seed(s.morphSeed, k + 1u) % 99999u;
        const f32 size = lerpf(1.f, rng.range(.45f, 1.f), s.bankVariety);
        const Preset& sub = preset(one.type);
        Vec3 box = mul3(sub.dims, Vec3{s.width, s.height, s.depth}) * size;
        // A sub-nuvem cabe na área (nunca maior que ela).
        box = Vec3{std::min(box.x, area.x), std::min(box.y, area.y * 1.6f), std::min(box.z, area.z)};
        one.boxScale = Vec3{box.x / std::max(.02f, sub.dims.x * s.width), box.y / std::max(.02f, sub.dims.y * s.height),
                            box.z / std::max(.02f, sub.dims.z * s.depth)};
        Draw d;
        pack(s, one, budget, d);
        const Vec3 dims{d.data[0].x, d.data[0].y, d.data[0].z};
        const f32 slot = (static_cast<f32>(k) + .5f) / static_cast<f32>(count) - .5f;
        const f32 x = std::clamp(slot * area.x + rng.range(-.25f, .25f) * area.x / static_cast<f32>(count),
                                 -.5f * (area.x - dims.x), .5f * (area.x - dims.x));
        const f32 z = rng.range(-.5f, .5f) * std::max(0.f, area.z - dims.z);
        const f32 y = -.5f * area.y + .5f * dims.y + rng.range(0.f, .12f) * area.y * s.bankVariety;
        d.center = Vec3{x, y, z};
        d.local = Mat4::translation(d.center) * Mat4::scale(dims);
        out.push_back(d);
    }
}

u32 fresh_seed() noexcept {
    static std::atomic<u32> counter{0};
    const u64 now = static_cast<u64>(std::chrono::steady_clock::now().time_since_epoch().count());
    const u32 h = mix_seed(static_cast<u32>(now) ^ static_cast<u32>(now >> 32), counter.fetch_add(1) + 0x51u);
    return 1u + h % 99998u;
}

} // namespace aurea::scene3d::cloud3d
