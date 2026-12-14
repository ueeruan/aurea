// =============================================================================
//  Aurea / scene3d / Terrain.hpp
//
//  TERRENO 3D procedural: uma paisagem inteira gerada no motor a partir de
//  poucas configurações (1.1.5).
//
//  Como a forma 3D e a Imagem 3D, o asset guarda só a RECEITA
//  ("aurea-terrain:..."): ao reabrir o projeto, desfazer ou exportar, a malha
//  e as texturas são geradas de novo, de forma determinística (a mesma
//  receita dá as mesmas alturas, bit a bit, na mesma build).
//
//  Etapas (generate_terrain_heights):
//    1. ruído (Perlin/fBm, ridged ou Voronoi) com escala, oitavas, persistência,
//       lacunaridade, semente e distorção de domínio;
//    2. MISTURA opcional com um segundo terreno gerado (peso uniforme, máscara
//       pela altura do primeiro ou máscara PINTADA);
//    3. mapa de altura importado (PNG 8/16 bits ou RAW 16 bits), misturado;
//    4. forma: queda radial (ilhas), expoente, platôs e terraços;
//    5. erosão hidráulica (gotas) e térmica (talude), com tempo limitado;
//    6. ESCULPIR: um mapa de altura DELTA (kTerrainDeltaSize²) somado no fim —
//       regerar com outros parâmetros mantém o que foi esculpido.
//
//  Materiais: quatro posições (chão, encosta, pico, praia), cada uma com um
//  material PBR pronto do motor (grama, rocha, neve, areia, terra, cascalho —
//  gerados por código, sem arquivos) ou os mapas PBR do usuário (os mesmos 6
//  mapas das texturas PBR da forma 3D). Os pesos saem da altura, da inclinação
//  e da curvatura; nitidez da mistura, repetição e projeção triplanar
//  (sem esticar nas encostas) são da receita. O resultado é ASSADO na CPU num
//  conjunto PBR único (cor, normal, ORM) e desenhado pelo MESMO shader PBR dos
//  modelos: luz, sombra, ambiente, câmera e export funcionam sem shader novo.
//
//  Unidades: metros (glTF, Y para cima). O terreno ocupa
//  [-size/2, size/2] em X e Z; a altura vai de 0 a maxHeight.
//  Coordenadas UV do terreno: u = X (0 esquerda), v = Z (0 fundo, −Z).
//
//  1.2.0 (bloco B) — SUPERFÍCIE, NEVE, ÁGUA e PINTURA. Tudo novo começa
//  DESLIGADO: uma receita antiga decodifica com os campos novos no padrão e
//  gera a mesma malha e as mesmas texturas, byte a byte.
//    F3 superfície: deslocamento de verdade dos vértices pelo mapa de altura
//       dos materiais (malha de detalhe mais fina conforme a qualidade),
//       anti-repetição (deslocamento por célula + mistura de escalas + ruído),
//       normal de detalhe (micro-relevo assado na resolução da textura) e o
//       triplanar das encostas (já existente) também no deslocamento.
//    F4 neve: camada própria por inclinação e altitude, espessura que levanta
//       a malha, montes no lado protegido do vento, bordas derretidas com a
//       rocha aparecendo, brilho em neve fina, sombras azuladas e cintilação
//       (pontos lisos que brilham com a câmera/luz) — assados.
//    F5 água: tipos (oceano, lago, rio, lagoa, cachoeira, pântano) com malha
//       própria; ondas em camadas pelo vento ANIMADAS por alvos de morph +
//       um clipe que repete sem emenda (prévia e export avaliam o mesmo
//       clipe no mesmo tempo); cor e transparência pela profundidade, espuma
//       na margem e nas cristas, ondulação fina repetida no normal, cáusticas
//       e névoa submersa no fundo, areia molhada na linha d'água; rio com
//       fluxo morro abaixo; cachoeira = cortina d'água nas quedas da margem +
//       névoa na base. "Simples" (tipo 0) é o plano antigo, igual.
//    F6 pintura: uma máscara pintada por camada de material (kTerrainPaintSize²),
//       somada por cima dos pesos automáticos; cada camada mascarável por
//       altura, inclinação ou curvatura.
// =============================================================================
#pragma once

#include "aurea/scene3d/Importer.hpp"
#include "aurea/scene3d/Shape3D.hpp"

#include <array>
#include <functional>
#include <string>
#include <vector>

namespace aurea::scene3d {

inline constexpr const char* kTerrainScheme = "aurea-terrain:";

enum class TerrainNoise : u32 { Perlin = 0, Ridged, Voronoi, Count };
enum class TerrainPreset : u32 { Mountains = 0, Hills, Dunes, Canyon, Islands, Plains, Count };
inline constexpr u32 kTerrainPresetCount = static_cast<u32>(TerrainPreset::Count);

/// Materiais prontos (gerados por código). A ordem atravessa as pontes.
enum class TerrainMaterialKind : u32 { Grass = 0, Rock, Snow, Sand, Dirt, Gravel, Count };
inline constexpr u32 kTerrainMaterialKindCount = static_cast<u32>(TerrainMaterialKind::Count);

/// Posições de material: 0 chão (plano), 1 encosta (íngreme), 2 pico (alto), 3 praia (perto da água).
inline constexpr u32 kTerrainSlots = 4;

/// Máscara da mistura do segundo terreno.
enum class TerrainBlendMask : u32 { Uniform = 0, Height, Painted, Count };
/// Como o segundo terreno entra: média ponderada, soma ou o maior.
enum class TerrainBlendMode : u32 { Mix = 0, Add, Max, Count };

/// Pincéis de esculpir (coordenadas UV do terreno).
enum class TerrainSculptOp : u32 { Raise = 0, Lower, Smooth, Flatten, PaintMask, EraseMask, Count };

/// Lado da grade DELTA (esculpir) e da máscara pintada: fixos, independentes
/// da resolução da malha (mudar a resolução não perde a escultura).
inline constexpr u32 kTerrainDeltaSize = 256;
inline constexpr u32 kTerrainMaskSize = 128;
/// 1.2.0 (F6): lado da máscara de pintura de cada camada de material.
inline constexpr u32 kTerrainPaintSize = 256;

/// 1.2.0 (F5): tipos de água. Simple = o plano antigo (cor e opacidade), igual.
enum class TerrainWaterType : u32 { Simple = 0, Ocean, Lake, River, Pond, Waterfall, Swamp, Count };
inline constexpr u32 kTerrainWaterTypeCount = static_cast<u32>(TerrainWaterType::Count);
/// 1.2.0 (F6): por onde cada camada pintada é mascarada.
enum class TerrainPaintMask : u32 { None = 0, Height, Slope, Curvature, Count };
/// 1.2.0 (F3–F5): qualidade das funções pesadas (malha de detalhe, malha e textura da água).
enum class TerrainQuality : u32 { Low = 0, Medium, High, Count };

/// Resolução da malha (vértices por lado): teto 256 em aparelho de pouca
/// memória e 512 nos outros.
inline constexpr u32 kTerrainMinResolution = 32;
inline constexpr u32 kTerrainMaxResolution = 512;
inline constexpr u32 kTerrainLowMemoryResolution = 256;

struct TerrainNoiseSpec {
    TerrainNoise type = TerrainNoise::Perlin;
    f32 scale = 3.0f;          ///< 0,25..32: quantos "morros" cabem no lado
    u32 octaves = 6;           ///< 1..10
    f32 persistence = 0.5f;    ///< 0,05..0,95
    f32 lacunarity = 2.0f;     ///< 1,5..3,5
    u32 seed = 1;
    f32 warp = 0.0f;           ///< 0..1 distorção de domínio
};

struct TerrainMaterialSlot {
    TerrainMaterialKind kind = TerrainMaterialKind::Grass;
    /// Mapas PBR do usuário (mesma ordem da forma 3D: cor base, normal,
    /// rugosidade, metálico, oclusão, altura). Com a cor base, trocam o material pronto.
    std::array<std::string, kShapePbrMapsPerSet> maps;
    Vec3 tint{1.0f, 1.0f, 1.0f};   ///< sRGB, multiplica a cor
};

struct TerrainSpec {
    TerrainPreset preset = TerrainPreset::Mountains;
    TerrainNoiseSpec noise;

    // --- Mistura com um segundo terreno ---------------------------------------
    bool blend = false;
    TerrainNoiseSpec second;
    f32 blendWeight = 0.5f;                    ///< 0..1
    TerrainBlendMask blendMask = TerrainBlendMask::Uniform;
    TerrainBlendMode blendMode = TerrainBlendMode::Mix;

    // --- Tamanho -----------------------------------------------------------------
    f32 size = 10.0f;          ///< lado em metros (1..100)
    u32 resolution = 256;      ///< vértices por lado (32..512)
    f32 maxHeight = 2.5f;      ///< metros (0,05..50)

    // --- Forma ---------------------------------------------------------------------
    f32 falloff = 0.0f;        ///< 0..1 queda radial (ilha)
    f32 exponent = 1.0f;       ///< 0,3..4 redistribuição (>1 vales largos, picos agudos)
    f32 plateau = 1.0f;        ///< 0..1 altura do platô (1 = sem platô)
    u32 terraces = 0;          ///< 0 = sem; 2..32 degraus
    f32 terraceStrength = 0.7f;///< 0..1

    // --- Erosão -------------------------------------------------------------------
    f32 hydraulic = 0.0f;      ///< 0..1 quantidade de gotas
    f32 thermal = 0.0f;        ///< 0..1 iterações
    f32 talus = 35.0f;         ///< graus (10..70): acima disso a encosta desmorona

    // --- Água ---------------------------------------------------------------------
    bool water = false;
    f32 seaLevel = 0.3f;       ///< 0..1 da altura máxima
    Vec3 waterColor{0.10f, 0.32f, 0.42f};   ///< sRGB
    f32 waterOpacity = 0.75f;

    // --- Materiais ----------------------------------------------------------------
    std::array<TerrainMaterialSlot, kTerrainSlots> slots;
    f32 snowLine = 0.72f;      ///< 0..1 (>1 = sem neve)
    f32 rockSlope = 32.0f;     ///< graus
    f32 shoreHeight = 0.04f;   ///< 0..0,3 acima do mar
    f32 curvature = 0.4f;      ///< -1..1: >0 rocha nas cristas, <0 nos vales
    f32 sharpness = 0.5f;      ///< 0..1 nitidez da mistura
    f32 tiling = 16.0f;        ///< repetições no lado (1..128)
    bool triplanar = true;
    u32 textureSize = 1024;    ///< 512/1024/2048 (teto do aparelho)

    // --- Mapa de altura importado ----------------------------------------------------
    std::string heightmapPath; ///< portátil ("docs:..."); vazio = só ruído
    f32 heightmapMix = 1.0f;   ///< 0..1

    // --- Esculpir e máscara pintada ---------------------------------------------------
    /// kTerrainDeltaSize² alturas somadas (unidades: fração de maxHeight). Vazio = nada esculpido.
    std::vector<f32> delta;
    /// kTerrainMaskSize² (0..255) onde o segundo terreno entra (blendMask = Painted). Vazio = nada pintado.
    std::vector<u8> mask;

    // --- 1.2.0 (F3) Superfície ------------------------------------------------------
    /// Qualidade das funções pesadas (TerrainQuality). Aparelho de pouca memória
    /// gera em Baixa sem mudar a receita salva.
    u32 surfaceQuality = 1;
    /// Força (0..1) do deslocamento pelo mapa de altura dos materiais. Em metros vale
    /// `terrain_displacement_meters`: proporcional ao ladrilho do material e à altura do
    /// terreno (antes, 0..2 m absolutos estraçalhavam o terreno padrão de 10 m × 2,5 m).
    f32 displacement = 0.0f;
    f32 antiTiling = 0.0f;     ///< 0..1 quebra da repetição da textura
    f32 detailNormal = 0.0f;   ///< 0..1 micro-relevo de detalhe no normal

    // --- 1.2.0 (F4) Neve --------------------------------------------------------------
    f32 snow = 0.0f;           ///< 0..1 quantidade (0 = sem camada de neve)
    f32 snowDepth = 0.1f;      ///< metros (0..5): espessura que levanta a malha
    f32 snowSlope = 40.0f;     ///< graus (10..80): acima disso a neve escorrega
    f32 snowDrift = 0.0f;      ///< 0..1 montes levados pelo vento (lado protegido)
    f32 snowMelt = 0.0f;       ///< 0..1 bordas derretidas, rocha aparecendo
    f32 snowSparkle = 0.5f;    ///< 0..1 cintilação
    f32 snowSubsurface = 0.5f; ///< 0..1 brilho em neve fina e sombras azuladas

    // --- 1.2.0 Vento (neve e água) ------------------------------------------------------
    f32 windDir = 45.0f;       ///< graus (0..360): para onde o vento sopra (0 = +X, 90 = +Z)
    f32 windStrength = 0.4f;   ///< 0..1

    // --- 1.2.0 (F5) Água ----------------------------------------------------------------
    TerrainWaterType waterType = TerrainWaterType::Simple;
    f32 waveHeight = 1.0f;     ///< 0..2 (× a onda do tipo)
    f32 waterClarity = 0.5f;   ///< 0..1 quanto se vê do fundo
    f32 foam = 0.5f;           ///< 0..1 espuma na margem e nas cristas
    f32 caustics = 0.5f;       ///< 0..1 cáusticas no fundo
    f32 wetShore = 0.5f;       ///< 0..1 areia molhada acima da linha d'água
    f32 flowSpeed = 0.5f;      ///< 0..1 correnteza (rio e cachoeira)

    // --- 1.2.0 (F6) Pintura de materiais --------------------------------------------------
    /// kTerrainPaintSize² (0..255) por camada; vazio = nada pintado. Aplicadas
    /// em ordem (0..3) por cima dos pesos automáticos.
    std::array<std::vector<u8>, kTerrainSlots> paint;
    std::array<TerrainPaintMask, kTerrainSlots> paintMaskBy{};
    /// Faixa 0..1 da máscara (altura 0..1; inclinação 0..90°; curvatura −1..1).
    std::array<f32, kTerrainSlots> paintMin{};
    std::array<f32, kTerrainSlots> paintMax{1.0f, 1.0f, 1.0f, 1.0f};

    TerrainSpec();
};

template <class Spec, class Visit>
void visit_terrain_paths(Spec& spec, Visit&& visit) {
    visit(spec.heightmapPath);
    for (auto& slot : spec.slots)
        for (auto& path : slot.maps) visit(path);
}

/// Receita de um preset ("um toque"): ruído, forma, erosão, água e materiais.
/// Tamanho, resolução, materiais do usuário, escultura e mapa importado são
/// de quem chama (apply_terrain_preset os mantém).
[[nodiscard]] TerrainSpec default_terrain(TerrainPreset preset);
/// Troca só a geração (ruído/forma/erosão/água/materiais prontos) pelo preset,
/// mantendo tamanho, resolução, mapas do usuário, escultura e máscara.
void apply_terrain_preset(TerrainSpec& spec, TerrainPreset preset);
/// Corta cada campo para a faixa válida; `maxResolution` = teto do aparelho.
void sanitize_terrain(TerrainSpec& spec, u32 maxResolution = kTerrainMaxResolution) noexcept;
[[nodiscard]] const char* terrain_preset_key(TerrainPreset preset) noexcept;
[[nodiscard]] const char* terrain_material_key(TerrainMaterialKind kind) noexcept;

[[nodiscard]] std::string encode_terrain(const TerrainSpec& spec);
[[nodiscard]] bool decode_terrain(const std::string& source, TerrainSpec& out);
[[nodiscard]] inline bool is_terrain_source(const std::string& source) noexcept {
    return source.rfind(kTerrainScheme, 0) == 0;
}

/// Caminho guardado → arquivo legível. Nulo = o mesmo.
using TerrainPathResolver = std::function<std::string(const std::string&)>;

/// Campo de alturas (N×N, N = resolution), 0..1 da altura máxima antes da
/// água. `withDelta` = soma a escultura. Determinístico. O resultado sem a
/// escultura fica num cache pequeno por receita (esculpir não regera o ruído).
[[nodiscard]] std::vector<f32> generate_terrain_heights(const TerrainSpec& spec, const TerrainPathResolver& resolve = {},
                                                        bool withDelta = true);

/// Gera a malha e as texturas. `reuseTextures` (opcional): durante um arrasto
/// de pincel reaproveita as texturas já assadas (só a malha muda; o fim do
/// gesto assa de novo). Imagens ilegíveis não impedem o terreno.
/// 1.2.0: `draftTextureSize` > 0 = durante a pincelada de PINTURA assa as
/// texturas num lado menor (o fim do gesto assa no tamanho da receita).
[[nodiscard]] ImportResult build_terrain(const TerrainSpec& spec, const TerrainPathResolver& resolve = {},
                                         u32 maxTextureSize = 2048, u64 memoryBudget = 256ull << 20,
                                         const SceneAsset* reuseTextures = nullptr, u32 draftTextureSize = 0);

/// 1.2.0 (F6): uma pincelada de PINTURA de material na camada `slot`.
/// `softness` 0 = borda dura, 1 = borda suave. Pintar uma camada tira a tinta
/// das camadas de cima no mesmo lugar (a camada pintada aparece). `erase` apaga.
bool terrain_paint(TerrainSpec& spec, u32 slot, bool erase, const f32* uv, u32 count, f32 radius, f32 strength,
                   f32 softness);

/// 1.2.0 (F5): cor sugerida (sRGB) do tipo de água — trocar o tipo na ponte
/// leva junto a cor, a menos que a cor também tenha mudado na mesma chamada.
[[nodiscard]] Vec3 terrain_water_type_color(TerrainWaterType type) noexcept;

/// Uma pincelada (lista de pontos UV 0..1, `count` pontos) na receita: muda
/// `spec.delta` (Raise/Lower/Smooth/Flatten) ou `spec.mask` (PaintMask/EraseMask).
/// `radius` em UV (0,005..0,5), `strength` 0..1. `flattenTarget` (0..1+) só no
/// Flatten: a altura que o pincel busca (a do primeiro toque). Devolve falso
/// se nada mudou.
bool terrain_sculpt(TerrainSpec& spec, TerrainSculptOp op, const f32* uv, u32 count, f32 radius, f32 strength,
                    f32 flattenTarget, const TerrainPathResolver& resolve = {});
/// Altura final (0..1 da máxima) no ponto UV — alvo do Flatten.
[[nodiscard]] f32 terrain_height_at(const TerrainSpec& spec, f32 u, f32 v, const TerrainPathResolver& resolve = {});

/// Prévia de cima (relevo sombreado com as cores dos materiais e, com a
/// máscara pintada, a máscara em vermelho): `size`² RGBA8 sRGB.
[[nodiscard]] std::vector<u8> terrain_preview(const TerrainSpec& spec, u32 size, const TerrainPathResolver& resolve = {});

/// Mapa de altura: PNG cinza 16 bits ou RAW 16 bits little-endian (N×N).
enum class TerrainHeightmapFormat : u32 { Png16 = 0, Raw16 = 1 };
[[nodiscard]] bool encode_terrain_heightmap(const std::vector<f32>& heights, u32 side, TerrainHeightmapFormat format,
                                            std::vector<u8>& out);
/// Lê PNG (8 ou 16 bits, cinza ou cor → luminância), JPEG ou RAW 16 bits
/// quadrado (.raw/.r16, pelo tamanho do arquivo). Alturas 0..1.
/// 1.2.0 (F3): a amplitude do deslocamento em metros para a força `s.displacement`:
/// 100% = meio ladrilho do material (lado / repetições), no máximo ¼ da altura máxima.
[[nodiscard]] f32 terrain_displacement_meters(const TerrainSpec& s) noexcept;

[[nodiscard]] bool decode_terrain_heightmap(const std::vector<u8>& bytes, std::vector<f32>& heights, u32& side);
[[nodiscard]] bool load_terrain_heightmap(const std::string& path, std::vector<f32>& heights, u32& side);

/// A receita como números para as pontes (a mesma ordem nas duas plataformas).
/// Os campos marcados "só leitura" são ignorados em terrain_from_fields.
namespace terrain_field {
inline constexpr u32 Preset = 0, NoiseType = 1, Scale = 2, Octaves = 3, Persistence = 4, Lacunarity = 5, Seed = 6,
    Warp = 7, Size = 8, Resolution = 9, MaxHeight = 10, Falloff = 11, Exponent = 12, Plateau = 13, Terraces = 14,
    TerraceStrength = 15, Hydraulic = 16, Thermal = 17, Talus = 18, Water = 19, SeaLevel = 20, WaterR = 21,
    WaterG = 22, WaterB = 23, WaterOpacity = 24, Blend = 25, SecondType = 26, SecondScale = 27, SecondOctaves = 28,
    SecondPersistence = 29, SecondSeed = 30, BlendWeight = 31, BlendMask = 32, BlendMode = 33, SnowLine = 34,
    RockSlope = 35, ShoreHeight = 36, Curvature = 37, Sharpness = 38, Tiling = 39, Triplanar = 40, TextureSize = 41,
    Slot0 = 42, Slot1 = 43, Slot2 = 44, Slot3 = 45, HeightmapMix = 46,
    HasHeightmap = 47,  ///< só leitura
    HasSculpt = 48,     ///< só leitura
    HasMask = 49,       ///< só leitura
    CustomMaps = 50,    ///< só leitura: bit (slot*6 + mapa) = mapa do usuário instalado
    MaxResolution = 51, ///< só leitura: teto do aparelho (a ponte preenche)
    // 1.2.0 (bloco B)
    SurfaceQuality = 52, Displacement = 53, AntiTiling = 54, DetailNormal = 55,
    Snow = 56, SnowDepth = 57, SnowSlope = 58, SnowDrift = 59, SnowMelt = 60, SnowSparkle = 61, SnowSubsurface = 62,
    WindDir = 63, WindStrength = 64,
    WaterType = 65, WaveHeight = 66, WaterClarity = 67, Foam = 68, Caustics = 69, WetShore = 70, FlowSpeed = 71,
    PaintMaskBy0 = 72,  ///< 72..75 (TerrainPaintMask por camada)
    PaintMin0 = 76,     ///< 76..79
    PaintMax0 = 80,     ///< 80..83
    HasPaint = 84,      ///< só leitura: bit por camada pintada
    Count = 85;
}
inline constexpr u32 kTerrainFields = terrain_field::Count;
void terrain_to_fields(const TerrainSpec& spec, f32* out) noexcept;
void terrain_from_fields(const f32* in, TerrainSpec& spec) noexcept;

} // namespace aurea::scene3d
