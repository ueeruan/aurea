// =============================================================================
//  Aurea / scene3d / Text3D.hpp
//
//  Texto 3D: os contornos vetoriais da fonte (os mesmos do texto 2D) viram
//  MALHA — frente e fundo triangulados (com os furos das letras: "o", "a",
//  "B"...) e as laterais extrudadas com normais suaves nas curvas e vincadas
//  nos cantos. Com o chanfro ligado, a silhueta é recuada em anéis
//  interpolados por um perfil (reto = chanfro, redondo = filete): a malha
//  ganha frente/fundo menores, uma parede lateral entre os dois e o anel de
//  chanfro em cada ponta. É geometria de verdade — nada de brilho fingindo.
//
//  O texto entra no MESMO PBR dos modelos importados: metal, rugosidade,
//  especular, oclusão, emissão, HDRI/IBL, luzes, sombras. Nada de renderer
//  especial de texto. Frente, lateral e chanfro podem ter materiais
//  diferentes (o caso clássico: frente branca, chanfro cromado, lateral preta).
//
//  O asset guarda só a RECEITA (texto, geometria, materiais, alinhamento) no
//  caminho de origem; ao reabrir o projeto a malha é gerada de novo. A
//  geometria (contornos + triangulação + chanfro) tem cache próprio por
//  receita geométrica, então mexer só na cor não refaz o trabalho caro.
// =============================================================================
#pragma once

#include "aurea/scene3d/Importer.hpp"

#include <string>
#include <vector>
#include <functional>

namespace aurea::text { class Font; }
namespace aurea { struct Layer; struct LayerAnimator; }

namespace aurea::scene3d {

/// Material de uma região do texto. Só os campos que o PBR do Aurea lê.
struct Text3DMaterial {
    Vec4 color{1.0f, 1.0f, 1.0f, 1.0f};   ///< sRGB
    f32  metallic = 0.0f;
    f32  roughness = 0.35f;
    f32  specular = 1.0f;                 ///< KHR_materials_specular
    f32  occlusion = 1.0f;
    Vec3 emissive{0.0f, 0.0f, 0.0f};      ///< linear
    f32  emissiveStrength = 1.0f;
};

struct Text3DSpec {
    std::string content = "Texto";
    std::string fontPath;
    std::string texturePath;             ///< Portable custom base-colour image; empty = material only.
    u32 animation = 0;                  ///< 0 parado, 1 onda, 2 giro X, 3 giro Y, 4 giro Z
    f32 animationDuration = 2.0f;
    f32 animationStagger = 0.12f;
    f32 animationAmount = 0.3f;          ///< onda: alturas de letra; giro: voltas
    bool separateGlyphs = false;         ///< Opt-in mesh per visible glyph; no generated animation.
    u32 surfaceFinish = 0;               ///< 0 smooth, 1 brushed, 2 scratched, 3 hammered, 4 weathered metal.
    f32  depth = 0.25f;                   ///< profundidade, em "alturas de letra" (1 = o tamanho da fonte)
    u32  alignment = 1;                   ///< 0 esquerda, 1 centro, 2 direita

    // --- material da FRENTE (e das outras regiões, se `regionMaterials` for falso)
    Vec4 color{1.0f, 1.0f, 1.0f, 1.0f};   ///< sRGB
    f32  metallic = 0.0f;
    f32  roughness = 0.35f;
    f32  specular = 1.0f;
    f32  occlusion = 1.0f;
    Vec3 emissive{0.0f, 0.0f, 0.0f};      ///< sRGB
    f32  emissiveStrength = 1.0f;

    // --- geometria: chanfro -------------------------------------------------
    // O chanfro RECUA a frente e o fundo em `bevelWidth` e gasta `bevelDepth`
    // do comprimento para chegar lá, num perfil entre reto (0) e filete
    // redondo (1) amostrado em `bevelSegments` anéis. `bevelDepth` é limitado
    // a 45 % de `depth` para as duas pontas não se cruzarem; se a silhueta não
    // comportar `bevelWidth` (letra fina, traço estreito) o recuo é reduzido
    // até caber — a malha sai sempre fechada.
    bool bevel = false;
    f32  bevelWidth = 0.02f;
    f32  bevelDepth = 0.02f;
    u32  bevelSegments = 3;               ///< 1..8
    f32  bevelRoundness = 1.0f;           ///< 0 = chanfro reto, 1 = filete redondo

    // --- materiais por região -----------------------------------------------
    bool regionMaterials = false;         ///< false = o material acima vale nas três regiões
    Text3DMaterial side;
    Text3DMaterial bevelMat;              ///< `bevelMat` porque `bevel` já é o interruptor

    // --- estilo (0.5.4) -------------------------------------------------------
    // 0 = Padrão (o PBR acima). 1 = CARTOON: cor chapada (cel, 2 faixas, sem
    // reflexo), frente na `color`, lateral num tom mais escuro dela (ou na
    // `toonSideColor`), faixa de brilho no chanfro de cima e CONTORNO escuro na
    // silhueta e nos vincos frente/lateral (casco invertido + linhas de vinco,
    // largura em px da composição — a mesma em qualquer resolução, com keyframe
    // na trilha TrackProperty::Text3DOutline). A receita só grava estes campos
    // com o estilo ligado: projeto antigo = os mesmos bytes e o mesmo desenho.
    u32  style = 0;
    bool toonSideAuto = true;             ///< lateral = tom mais escuro da frente
    Vec4 toonSideColor{0.62f, 0.2f, 0.3f, 1.0f};   ///< sRGB; vale com toonSideAuto falso
    f32  toonHighlight = 0.45f;           ///< 0..1: força da faixa clara (0 = sem)
    Vec4 outlineColor{0.106f, 0.098f, 0.176f, 1.0f}; ///< sRGB
    f32  outlineWidth = 8.0f;             ///< px da composição; 0 = sem contorno

    // --- estilo Brilho (2.0.0) ------------------------------------------------
    // 2 = BRILHO: cor de exibição (sem luz de cena). A frente é a `color` tingida
    // pelo brilho, mais forte nas bordas da letra; a lateral é escura e reflete o
    // brilho perto da frente; atrás de tudo, um halo difuso. No meio do texto o
    // brilho é `glowColor`; nas pontas, `glowEdgeColor`. `dropLength` > 0 puxa a
    // lateral na direção `dropAngle` (o bloco comprido na diagonal). A lateral
    // usa toonSideAuto/toonSideColor. Só é gravado com o estilo ligado.
    Vec4 glowColor{0.24f, 0.44f, 0.95f, 1.0f};      ///< sRGB
    Vec4 glowEdgeColor{0.40f, 0.78f, 0.88f, 1.0f};  ///< sRGB
    f32  glowSize = 0.75f;                ///< alcance do halo, em alturas de letra; 0 = sem halo
    f32  glowStrength = 0.75f;            ///< 0..1
    f32  dropLength = 0.0f;               ///< alturas de letra
    f32  dropAngle = 45.0f;               ///< graus; 0 = direita, 90 = para baixo

    // Layout helicoidal em torno de Z, independente do perfil de cada letra.
    bool helix = false;
    f32 helixRadius = 2.25f;              ///< alturas de letra
    f32 helixTurns = 1.5f;
    f32 helixPitch = 1.1f;                ///< avanço em Z por volta, em alturas de letra
    f32 helixPhase = 0.0f;                ///< graus, no meio do texto
    bool tubular = false;                ///< contornos como tubos redondos, sem preencher a letra
    f32 tubeRadius = .045f;               ///< raio da seção circular, em alturas de letra

    [[nodiscard]] Text3DMaterial front_material() const noexcept {
        Text3DMaterial m;
        m.color = color;
        m.metallic = metallic;
        m.roughness = roughness;
        m.specular = specular;
        m.occlusion = occlusion;
        m.emissive = emissive;
        m.emissiveStrength = emissiveStrength;
        return m;
    }
};

/// Prefixo do caminho de origem de um asset de texto 3D.
inline constexpr const char* kText3DScheme = "aurea-text3d:";

/// Text3DSpec::style.
inline constexpr u32 kText3DStyleStandard = 0;
inline constexpr u32 kText3DStyleCartoon = 1;
/// Material pronto que liga o estilo Cartoon (apply_text3d_material_preset).
inline constexpr u32 kText3DPresetCartoon = 14;
inline constexpr u32 kText3DPresetInkPoster = 15;
/// Brilho (2.0.0) e Brilho longo (a lateral comprida na diagonal).
inline constexpr u32 kText3DStyleGlow = 2;
inline constexpr u32 kText3DPresetGlow = 16;
inline constexpr u32 kText3DPresetGlowBlock = 17;
inline constexpr u32 kText3DMaterialPresetCount = 18;
/// Índice do material do HALO no asset de um texto Brilho.
inline constexpr u32 kText3DHaloMaterial = 3;
inline constexpr f32 kText3DGlowMaxSize = 2.0f;
inline constexpr f32 kText3DDropMaxLength = 20.0f;
/// Teto da largura do contorno (px da composição).
inline constexpr f32 kText3DOutlineMaxWidth = 64.0f;
/// Índice do material do CONTORNO no asset de um texto Cartoon (frente,
/// lateral, chanfro, contorno).
inline constexpr u32 kText3DOutlineMaterial = 3;

/// A lateral automática do Cartoon: o mesmo matiz da frente, mais escuro e
/// mais saturado (sRGB entra e sai).
[[nodiscard]] Vec4 text3d_cartoon_side_color(Vec4 front) noexcept;
/// A lateral que o Cartoon desenha (automática ou a escolhida).
[[nodiscard]] inline Vec4 text3d_cartoon_side(const Text3DSpec& s) noexcept {
    return s.toonSideAuto ? text3d_cartoon_side_color(s.color) : s.toonSideColor;
}

/// A lateral do Brilho (automática = quase preta, no tom do brilho).
[[nodiscard]] inline Vec4 text3d_glow_side(const Text3DSpec& s) noexcept {
    return s.toonSideAuto ? Vec4{0.02f + s.glowColor.x * 0.03f, 0.02f + s.glowColor.y * 0.03f, 0.035f + s.glowColor.z * 0.03f, 1.0f}
                          : s.toonSideColor;
}

/// Contorno do Cartoon (TOON OUTLINE) sobre as primitivas já prontas de uma
/// malha fechada: acrescenta UMA primitiva com o material `material`, feita de
///  · CASCO: os triângulos com a ordem invertida e a normal suavizada por
///    posição (o vértice do shader empurra para fora, em px de tela);
///  · VINCOS: um quadrilátero por aresta cujo ângulo entre as faces passa de
///    `creaseDegrees` (frente/lateral, cantos vivos das laterais, fundo): a
///    posição é uma ponta, a "normal" guarda a OUTRA ponta e uv1 = (lado, 1);
///    o shader abre o quadrilátero em px de tela (casco: uv1.y = 0).
/// Falso se a malha não tem triângulo útil. Exposta para os testes do motor.
bool append_toon_outline(std::vector<Primitive>& primitives, i32 material, f32 creaseDegrees = 35.0f);

[[nodiscard]] std::string encode_text3d(const Text3DSpec& spec);
[[nodiscard]] bool decode_text3d(const std::string& source, Text3DSpec& out);
/// Traz cada campo da receita para a faixa que a malha aceita; NaN/inf voltam
/// ao padrão. Usado ao ler a receita (projeto antigo/corrompido) e antes de
/// gerar a malha de uma edição (as pontes não validam o que a UI manda).
void sanitize_text3d(Text3DSpec& spec) noexcept;
[[nodiscard]] std::shared_ptr<const text::Font> text3d_font(const Text3DSpec& spec);
/// Shared material recipes for both mobile UIs; content, font and animation are preserved.
[[nodiscard]] bool apply_text3d_material_preset(Text3DSpec& spec, u32 preset) noexcept;

/// Chave do cache de geometria (fonte + parâmetros + conteúdo). Exposta para o
/// teste que prende a propriedade que interessa: ela NÃO pode mudar quando o
/// objeto `Font` muda de endereço, nem ser a mesma para fontes diferentes.
[[nodiscard]] std::string text3d_geometry_key(const text::Font& font, const Text3DSpec& spec);

/// Triangula um polígono com furos (anel 0 = borda, demais = furos; qualquer
/// orientação). Índices sobre os pontos concatenados na ordem dos anéis.
/// Falso se sobrar área sem triângulo (polígono degenerado).
bool triangulate_polygon(const std::vector<std::vector<Vec2>>& rings, std::vector<u32>& out);

/// Maior recuo que um contorno fechado comporta sem que nenhuma aresta vire do
/// avesso (o traço é mais estreito que 2 × recuo). É o teto do chanfro: um
/// contorno com um traço fino tem o dele, e o do vizinho não o piora.
[[nodiscard]] f32 contour_offset_limit(const std::vector<Vec2>& contour);

/// Recua um contorno fechado em `amount` na direção do MATERIAL (o lado
/// esquerdo da aresta — a orientação é normalizada: borda anti-horária, furo
/// horário). Junta os vértices pela bissetriz com limite de mitra. O número de
/// vértices não muda, então os anéis do chanfro casam entre si. Falso se o
/// recuo não é seguro (traço mais estreito que 2 × `amount`).
[[nodiscard]] bool offset_contour(const std::vector<Vec2>& contour, f32 amount, std::vector<Vec2>& out);

/// Gera a malha do texto. Unidades: 1 = a altura da fonte; Y para cima,
/// frente olhando para +Z (convenção glTF).
[[nodiscard]] ImportResult build_text3d(const text::Font& font, const Text3DSpec& spec,
    const std::function<std::string(const std::string&)>& resolvePath = {},
    u32 maxTextureSize = 2048, u64 memoryBudget = 64ull << 20);

/// User-keyframed glyph transforms, shared by preview, shadows and export.
void apply_text3d_layout(const SceneAsset& asset, const Layer& layer, f64 localTime, std::vector<Mat4>& nodeWorld);

// --- Animação de texto 3D ------------------------------------------------------
// Não é um segundo sistema: são os ANIMADORES DE CAMADA (Layer::layerAnimators,
// timeline/LayerAnimator.hpp) com unidade letra/palavra/linha — a mesma conta de
// progresso, atraso entre unidades, curva e entrada/saída do texto 2D —
// aplicados em cada nó de letra da malha (as letras precisam estar separadas,
// Text3DSpec::separateGlyphs). Posição: 100 px do animador = 1 altura de letra;
// Y do animador para baixo (como no 2D), Y da cena para cima.

/// Aplica os animadores por unidade da camada nas letras (`nodeWorld`, pivô no
/// centro de cada letra) e devolve a opacidade por nó (vazio = nada animado).
/// Chamado no mesmo lugar do layout: preview, sombras e export.
void apply_text3d_animators(const SceneAsset& asset, const Layer& layer, f64 localTime, f64 fps, std::vector<Mat4>& nodeWorld,
                            std::vector<f32>& nodeOpacity, std::vector<Vec4>* nodeFill = nullptr);

/// Presets (dados): 0 Fade, 1 Subir, 2 Cair, 3 Pop, 4 Giro Y, 5 Virar X,
/// 6 Máquina de escrever, 7 Onda, 8 Cascata 3D, 9 Zoom, 10 Balanço,
/// 11 Acender (sobe girando, na cor do halo, e clareia depois de assentar),
/// 12 Flutuar (cada letra com o seu balanço e a palavra girando devagar).
inline constexpr u32 kText3DAnimPresetCount = 13;
inline constexpr i32 kText3DAnimIgnite = 11, kText3DAnimDrift = 12;
/// Modo do preset: entrada, saída (no fim da camada, ordem invertida) e loop.
enum Text3DAnimMode : u32 { kText3DAnimIn = 0, kText3DAnimOut = 1, kText3DAnimLoop = 2, kText3DAnimModeCount = 3 };

/// Escreve o preset como animador de camada + keyframes do progresso,
/// SUBSTITUINDO o preset do mesmo modo (entrada, saída e loop convivem).
/// `preset` < 0 só remove o do modo. `unit` 1 letra, 2 palavra, 3 linha;
/// `unitCount` = quantas unidades o texto tem (a saída termina a última no fim
/// da camada); `durationSec` = cada unidade; `staggerMs` = atraso entre elas.
bool apply_text3d_anim_preset(Layer& layer, i32 preset, u32 mode, u32 unit, u32 unitCount, f32 durationSec, f32 staggerMs,
                              f64 fps);
/// Preset que o animador aplica (−1 = animador do usuário) e o modo dele.
[[nodiscard]] i32 text3d_anim_preset_of(const LayerAnimator& a, u32* mode = nullptr) noexcept;

} // namespace aurea::scene3d
