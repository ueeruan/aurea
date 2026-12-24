// =============================================================================
//  Aurea / scene3d / SceneRenderer.hpp
//
//  O 3D dentro do renderer do Aurea — não um motor à parte.
//
//  O Renderer agrupa layers 3D consecutivas da pilha num "grupo 3D"; o grupo
//  vira passes no MESMO FrameGraph (profundidade + PBR, depois sombra/IBL
//  quando entrarem) e sai numa textura linear pré-multiplicada do tamanho da
//  composição, que o compositor desenha na posição do grupo na pilha. Layers
//  2D entre duas layers 3D quebram o grupo: a ordem da pilha continua valendo
//  (regra da composição, ver SCENE3D.md).
//
//  Recursos de GPU por ASSET (GpuModel), compartilhados por todas as layers
//  que usam o mesmo modelo: duas layers do mesmo GLB = uma cópia na GPU.
// =============================================================================
#pragma once

#include "aurea/memory/Arena.hpp"
#include "aurea/render/FrameGraph.hpp"
#include "aurea/render/ShaderLibrary.hpp"
#include "aurea/scene3d/Environment.hpp"
#include "aurea/scene3d/Cloud3D.hpp"
#include "aurea/scene3d/Deform3D.hpp"
#include "aurea/effects/MotionTile.hpp"
#include "aurea/effects/RasterExtrude.hpp"
#include "aurea/effects/Shatter3D.hpp"
#include "aurea/effects/DepthRelief.hpp"

#include <utility>
#include <vector>
#include "aurea/scene3d/SceneAsset.hpp"
#include "aurea/timeline/Layer.hpp"

#include <algorithm>
#include <future>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <vector>

namespace aurea::scene3d {

struct GpuPrimitive {
    u32  firstIndex = 0;
    u32  indexCount = 0;
    /// Níveis de detalhe (0 = o próprio firstIndex/indexCount).
    static constexpr u32 kMaxLods = 3;
    u32  lodFirst[kMaxLods]{};
    u32  lodCount[kMaxLods]{};
    u32  lodLevels = 1;
    i32  vertexOffset = 0;
    u32  vertexCount = 0;
    i32  material = -1;
    bool skinned = false;
    Aabb bounds{};
};

struct GpuMaterial {
    Material factors;                  ///< cópia dos fatores (o asset é imutável)
    TextureHandle tex[5]{};            ///< base, mr, normal, oclusão, emissiva
    SamplerHandle samp[5]{};
    /// 0.3.6 textura do material vinda da timeline: a cor de base é esta
    /// imagem do GRAFO deste quadro (a camada desenhada antes da cena), no
    /// lugar de `tex[0]`. Só nas cópias por instância; o asset não tem.
    FGTexture graphBase{};
    u32 finishProfile = 0;
    bool explicitBaseTexture = false;
};

/// Os buffers e texturas de UM asset na GPU.
class GpuModel {
public:
    [[nodiscard]] Status upload(GPUBackend& gpu, const SceneAsset& asset) noexcept;
    void release(GPUBackend& gpu) noexcept;

    BufferHandle positions{}, shading{}, skin{}, indices{};
    IndexType indexType = IndexType::U32;
    std::vector<std::vector<GpuPrimitive>> meshes;   ///< por malha do asset
    // Immutable asset topology, prepared once at upload. Hierarchy/joint nodes
    // remain in the pose, but need no per-frame morph/shadow/draw traversal.
    std::vector<u32> drawableNodes;
    std::vector<u32> morphNodes;
    std::vector<GpuMaterial> materials;
    GpuMaterial defaultMaterial;
    u64 geometryBytes = 0;
    u64 textureBytes = 0;

private:
    std::vector<TextureHandle> ownedTextures_;
    std::vector<SamplerHandle> ownedSamplers_;
};

enum class LightKindGpu : u8 { Directional = 0, Point, Spot };

struct SceneLight {
    LightKindGpu kind = LightKindGpu::Directional;
    Vec3 position{0, 0, 0};           ///< mundo (px)
    Vec3 direction{0, 1, 0};          ///< para onde a luz aponta (mundo)
    Vec3 color{1, 1, 1};
    /// Já em unidades do mundo do Aurea (px). Direcional: irradiância.
    /// Ponto/spot: candela × (px/m)² — o Renderer converte a intensidade da
    /// luz (candela, KHR_lights_punctual) com a escala da composição
    /// (`scene_pixels_per_meter`), e a queda 1/d² do shader em px dá o mesmo
    /// que 1/d² em metros.
    f32  intensity = 1.0f;
    f32  range = 0.0f;
    f32  innerCone = 0.0f, outerCone = 0.7853982f;
    /// Só a primeira DIRECIONAL com sombra projeta (mapa ortográfico ajustado
    /// aos modelos do grupo).
    bool castShadows = false;
    /// Viés constante da sombra (LightData::shadowBias): 0,001 = meio texel do
    /// mapa em profundidade de mundo (o normal offset faz o grosso).
    f32  shadowBias = 0.001f;
    f32  shadowStrength = 1.0f;
    /// Tamanho da fonte (tangente do raio angular): a penumbra do PCSS tem
    /// largura ≈ 2·tan·(distância bloqueador → receptor). 0,04 ≈ 2,3° — uma
    /// caixa de luz de estúdio; o sol real é ~0,0047.
    f32  sourceRadius = 0.04f;
};

/// Sombra da composição (ShadowSettings): o nível de qualidade (HeavyQuality)
/// escolhe mapa e amostras; isto só SOBE o piso ou ajusta o viés — o padrão
/// de um projeto antigo (sem nada escolhido) não perde a sombra suave.
struct SceneShadowSettings {
    f32  normalBias = 0.02f;   ///< normal offset: 0,02 = 1,5 texel do mapa (escala linear)
    bool softShadows = false;  ///< true = PCSS até no BAIXO/MÉDIO
    u32  pcfSamples = 0;       ///< piso de amostras do PCF (0 = o do nível)
    u32  mapResolution = 0;    ///< piso do lado do mapa (0 = o do nível)
};

/// Escala física da cena 3D: a altura do quadro da composição vale 2 m no
/// plano Z = 0 (a câmera padrão mostra esse plano 1:1 em pixels). Assim uma
/// luz pontual de 8 cd a ~1 altura de distância dá ~1,9 de irradiância — a
/// mesma ordem da direcional padrão (3) — em qualquer resolução da composição.
[[nodiscard]] inline f32 scene_pixels_per_meter(u32 compHeight) noexcept {
    return std::max(1.0f, static_cast<f32>(compHeight) * 0.5f);
}

/// O ambiente (luz de imagem) de uma cena — ou de UM objeto, quando ele tem o
/// seu (v22). Nulo = estúdio neutro.
struct SceneEnvironment {
    bool showBackground = false;
    u64  hdriKey = 0;
    std::shared_ptr<const HdriPixels> hdri;
    f32  intensity = 1.0f;
    f32  exposure = 1.0f;
    f32  rotation = 0.0f;              ///< radianos em torno do eixo vertical
    /// Altura da luz: radianos em torno do eixo X da câmera (+ = a luz sobe),
    /// aplicada antes do giro. Só o ambiente próprio de um objeto usa (a luz do
    /// objeto com keyframe, Layer::environmentElevation); 0 = o de sempre.
    f32  elevation = 0.0f;
    /// Desfoque do fundo visível, 0..1 (EnvironmentSettings::backgroundBlur,
    /// lido como rugosidade: 0 = nítido; forte = o especular pré-filtrado).
    f32  backgroundBlur = 0.0f;
    Vec3 sky{0.80f, 0.85f, 0.95f};
    Vec3 ground{0.30f, 0.28f, 0.26f};
};

/// "Trocar textura 3D" num nó: a imagem (já na GPU, sRGB com mips, dona do
/// Renderer) no lugar da textura de cor do material, repetida `repeat` vezes.
struct SceneNodeTexture {
    u32 node = 0;
    TextureHandle texture{};
    f32 repeat = 1.0f;
    /// v76: deslocamento (em repetições da imagem, com o rolar do instante já
    /// somado) e giro (radianos) da textura — KHR_texture_transform.
    Vec2 offset{0.0f, 0.0f};
    f32 rotation = 0.0f;
};

/// TEXTURA DO MATERIAL (0.3.6, MaterialOverride::textureImage/textureLayer):
/// a cor de base de UM material do objeto vira uma imagem (`texture`, sRGB
/// com mips, dona do Renderer) ou uma camada da composição (`sourceLayer`),
/// que o Renderer desenha antes da cena neste quadro (`layerImage`). Sem
/// `layerImage` válida (camada fora do quadro, ou num ciclo recusado) o
/// material fica com o mapa do arquivo.
struct SceneMaterialTexture {
    u32 material = 0;
    TextureHandle texture{};
    u64 sourceLayer = 0;
    FGTexture layerImage{};
    /// Cor ajustada à mão (máscara RGB do ajuste): tinge a textura. Sem ela
    /// a cor de base vira branca (a imagem aparece com as cores dela).
    bool keepColor = false;
};

struct SceneInstance {
    /// Rigid exposure samples share immutable pose/material state. Only the
    /// transform and camera vary; a dense static glTF is never copied K times.
    std::shared_ptr<const SceneInstance> sharedPose;
    [[nodiscard]] const SceneInstance& pose() const noexcept { return sharedPose ? sharedPose->pose() : *this; }
    bool cameraOverride = false;
    Mat4 sampleViewProj = Mat4::identity();
    Mat4 sampleView = Mat4::identity();
    Vec3 sampleCameraPosition{};
    /// Dono compartilhado: apagar a layer no meio do frame não invalida o
    /// asset que o render ainda está desenhando.
    std::shared_ptr<const SceneAsset> asset;
    u64 assetKey = 0;
    Mat4 world = Mat4::identity();     ///< cena do modelo → mundo (px)
    std::vector<Mat4> nodeWorld;       ///< por nó, no espaço da cena (animação avaliada)
    std::vector<Mat4> jointMatrices;   ///< por skin, achatado (juntas × inversa de bind)
    std::vector<u32>  skinJointOffset; ///< início de cada skin em jointMatrices
    std::vector<std::vector<f32>> morphWeights;   ///< por nó (vazio = pesos da malha)
    std::vector<MaterialOverride> materials; ///< Per-instance factors; GPU/source assets remain shared.
    /// 0.5.4 Cartoon (Material::toon == 2): largura do contorno em NDC
    /// (2·px/largura e 2·px/altura da COMPOSIÇÃO — a mesma em qualquer
    /// resolução de render) e a cor dele (linear). Zero = sem contorno. O
    /// renderer aplica numa cópia do material do contorno; vem da receita ou da
    /// trilha TrackProperty::Text3DOutline (place_model, Renderer.cpp).
    Vec2 outlineNdc{0.0f, 0.0f};
    Vec4 outlineColor{0.0f, 0.0f, 0.0f, 1.0f};
    /// Opacidade por nó (vazio = tudo 1): letras do texto 3D animadas. Abaixo
    /// de 1 o nó mistura como transparente; perto de 0 nem desenha.
    std::vector<f32> nodeOpacity;
    std::vector<Vec4> nodeFill; ///< Linear RGB override and selector mix weight.
    /// Texturas trocadas por nó (efeito "Trocar textura 3D"). Fica na
    /// instância (não na pose): vale também com a pose compartilhada.
    std::vector<SceneNodeTexture> nodeTextures;
    /// Texturas trocadas por material (0.3.6). Também na instância: vale com a
    /// pose compartilhada e nos sub-quadros do desfoque.
    std::vector<SceneMaterialTexture> materialTextures;
    bool castShadows = true;
    /// 0.3.1 (eixo Z do modelo 3D com efeito): cópia de RECORTE de um objeto de
    /// outro grupo 3D — grava só a profundidade (cor e alfa 0), sem sombra. O
    /// grupo próprio do modelo com efeitos e os grupos vizinhos se recortam e o
    /// que está mais perto da câmera aparece, em qualquer ordem de camadas.
    bool holdout = false;
    /// MOSTRAR INTERIOR (Model3DData::interior): todo material deste objeto
    /// vira dupla face — sem recorte da face de trás, normal invertida no
    /// shader (pbr.frag), a mesma textura. Copiado nos sub-quadros do desfoque.
    bool doubleSided = false;
    bool unlitColors = false;
    bool sceneLightsFileUnlit = false;   ///< Layer::model.sceneLightsFileUnlit (relatório #21)
    bool fileLobes = false;              ///< Model3DData::fileLobes: as extensões de material do arquivo valem
    u64  layerKey = 0;                 ///< camada de origem (sub-quadros do desfoque)
    u32 replicaIndex = 0;              ///< 0 = sem repetidor, demais = cópia + 1
    u32 celBands = 0;
    /// NUVEM 3D com o efeito "Nuvem 3D" (Cloud3D.hpp) avaliado no instante.
    /// Nulo = nuvem antiga (o campo de sempre). Copiado nos sub-quadros.
    std::shared_ptr<const cloud3d::Settings> cloud;
    /// "Deformar 3D" (Deform3D.hpp) no instante; nulo = a malha como está. O
    /// asset já é o refinado. Copiado nos sub-quadros do desfoque.
    std::shared_ptr<const deform3d::Stack> deform;
    f32 replicaOpacity = 1.0f;
    Vec4 replicaTint{};
    bool motionBlur = false;           ///< a camada pede desfoque de movimento
    /// Ambiente PRÓPRIO deste objeto (v22). `ownEnvironment` falso = usa o do
    /// grupo. O estado é do objeto; os mapas na GPU são compartilhados por
    /// asset (a chave é o HDRI), então dois objetos com o mesmo HDRI custam um
    /// upload só.
    bool ownEnvironment = false;
    SceneEnvironment environment;
    /// 0.3.2 motion blur 3D por vetores (SceneFrame::velocity): clip ← cena do
    /// modelo no COMEÇO e no FIM do obturador desta instância (câmera e mundo
    /// no instante de cada ponta, com o "quanto" da camada). Falso = parada em
    /// relação à câmera dela (velocidade zero, mas ainda tapa o que está atrás).
    bool velocity = false;
    Mat4 velocityBegin = Mat4::identity();
    Mat4 velocityEnd = Mat4::identity();
};

/// 0.3.2 Motion blur 3D RÁPIDO (MotionBlurSettings::vectorBlur): o grupo é
/// desenhado UMA vez no centro do obturador; um passe só de geometria grava a
/// velocidade de tela de cada superfície visível (das duas posições de clip
/// por vértice, começo e fim), e a reconstrução espalha a cor ao longo dela
/// com pesos de profundidade (o objeto que anda borra sobre o fundo; o fundo
/// não vaza sobre um objeto parado na frente). O Renderer só liga quando a
/// velocidade representa o movimento (corpo rígido, trajeto quase reto, sem
/// transparente/plano/partícula/recorte); senão o grupo fica na acumulação.
struct SceneVelocity {
    bool enabled = false;
    /// Câmera do grupo no centro, no começo e no fim do obturador (clip ←
    /// mundo, a mesma conta das pontas das instâncias): o fundo (céu) recebe a
    /// velocidade só da rotação dela (ponto no infinito). O centro vem daqui,
    /// não da matriz do alvo, para a câmera parada dar velocidade ZERO exata.
    Mat4 viewProjCenter = Mat4::identity();
    Mat4 viewProjBegin = Mat4::identity();
    Mat4 viewProjEnd = Mat4::identity();
};

/// Lado do bloco (px) da reconstrução por vetores: a metade do rastro é
/// limitada a ele, então o rastro inteiro vai até 2× o bloco. Proporcional à
/// imagem — o preview em resolução menor dá o mesmo resultado em escala.
[[nodiscard]] inline u32 velocity_tile_size(u32 width, u32 height) noexcept {
    const u32 side = std::max(width, height);
    return std::clamp((side + 23u) / 24u, 4u, 96u);
}
/// Maior rastro (px, na resolução do alvo) que o caminho rápido representa.
[[nodiscard]] inline f32 velocity_max_length(u32 width, u32 height) noexcept {
    return 2.0f * static_cast<f32>(velocity_tile_size(width, height));
}
/// Reprojeção de um ponto no INFINITO (o céu): NDC no centro → (x·w, y·w, w)
/// no instante `to`. Só a parte 3×3 (linhas x, y, w; colunas 0..2) das duas
/// matrizes clip ← mundo entra; a translação da câmera não move o infinito.
/// Colunas 0..2 de `out` = a matriz 3×3. Falso = não invertível.
[[nodiscard]] bool velocity_sky_reprojection(const Mat4& center, const Mat4& to, Mat4& out) noexcept;

struct SceneCamera {
    Mat4 imageTransform = Mat4::identity(); ///< clip-to-clip framing of a tracked source
    Mat4 view = Mat4::identity();      ///< vista ← mundo (x direita, y baixo, z frente)
    Vec3 position{0, 0, 0};
    f32  fovY = 0.785f;                ///< radianos
    f32  nearZ = 1.0f;                 ///< px
    // --- Lente: profundidade de campo (CameraData, no instante) --------------
    bool dof = false;                  ///< falso = imagem toda nítida (câmera padrão/editor)
    f32  focusDistance = 0.0f;         ///< px do mundo, ao longo do eixo ótico
    f32  fStop = 2.8f;
    f32  blurAmount = 1.0f;            ///< × o círculo de confusão físico
    f32  pixelsPerMeter = 1.0f;        ///< scene_pixels_per_meter(altura da composição)
    /// 0.4.6: câmera paralela (CameraData::parallel): projeção ortográfica com
    /// `orthoHeight` px de altura visível. Sem profundidade de campo.
    bool orthographic = false;
    f32  orthoHeight = 0.0f;
};

/// Profundidade de campo pela LENTE FINA. Diâmetro do círculo de confusão no
/// sensor de um ponto a S2 com foco em S1 (tudo em mm):
///     c = f² / (N·(S1 − f)) · |S2 − S1| / S2
/// f = a focal equivalente do FOV vertical no sensor de 24 mm (12/tan(fovY/2),
/// vale também com FOV animado), N = f-stop; distâncias do mundo em px viram
/// mm pela escala física da cena. No quadro: c / 24 mm × altura (px); o raio
/// é a metade. Como S2 = nearZ / d (profundidade Z reversa de far infinito),
///     raio(d) = cocScale · (1 − focusOverNear · d)
/// — linear em d: negativo = antes do foco (perto), positivo = depois.
struct DofLens {
    f32 cocScale = 0.0f;       ///< px (raio no infinito, já × blurAmount)
    f32 focusOverNear = 0.0f;  ///< S1 / nearZ
    f32 maxRadius = 0.0f;      ///< teto do raio (px): o desfoque é limitado
    [[nodiscard]] bool active() const noexcept { return cocScale > 0.05f && maxRadius >= 0.5f; }
    /// Raio (px, com sinal) de um ponto a `depth` px do mundo no eixo ótico.
    [[nodiscard]] f32 radius_at_depth(f32 depth, f32 nearZ) const noexcept {
        const f32 d = nearZ / std::max(depth, 1e-3f);
        return std::clamp(cocScale * (1.0f - focusOverNear * d), -maxRadius, maxRadius);
    }
};
[[nodiscard]] DofLens dof_lens(const SceneCamera& camera, u32 imageHeight) noexcept;

/// LUZES NAS CAMADAS 2D EM 3D ("aceita luzes" do After Effects): o bloco do
/// `plane.frag` (std140, binding AUREA_PARAMS). Com pelo menos uma camada de
/// luz visível na composição, o plano recebe Lambert pela normal dele (N·L),
/// cor/intensidade, alcance e cone do spot, mais as luzes AMBIENTE; sem luz
/// nenhuma (`cameraPos.w = 0`) ele sai como no 2D — projeto antigo sem luz
/// não escurece. Intensidade como no AE: 1 = cor cheia de frente para a luz
/// (sem a queda 1/d² física dos modelos; só a janela do alcance).
inline constexpr u32 kPlaneMaxLights = 8;
struct PlaneLightBlock {
    Mat4 worldFromLayer = Mat4::identity();   ///< mundo (px) ← px da camada
    Vec4 cameraPos{0, 0, 0, 0};               ///< xyz = câmera (mundo); w = 1 iluminado, 0 sem luz (2D)
    Vec4 ambient{0, 0, 0, 0};                 ///< rgb = soma das luzes ambiente
    Vec4 lightCount{0, 0, 0, 0};              ///< x = luzes ativas
    Vec4 lightPos[kPlaneMaxLights]{};         ///< xyz = posição (ponto/spot) ou direção PARA a luz; w = tipo (0 dir, 1 ponto, 2 spot)
    Vec4 lightColor[kPlaneMaxLights]{};       ///< rgb × intensidade; w = alcance (0 = infinito)
    Vec4 lightSpot[kPlaneMaxLights]{};        ///< xyz = direção do feixe; w = cos do cone externo
    Vec4 lightSpot2[kPlaneMaxLights]{};       ///< x = cos do cone interno
};

/// Tudo que um grupo 3D precisa para um frame. Montado no prepare (com o
/// modelo travado), consumido no render (sem trava).
/// Camada 2D no espaço 3D desenhada dentro da cena (profundidade de verdade
/// com os modelos e as outras camadas 3D). A textura é a imagem final da
/// camada (efeitos aplicados); clipFromLayer = projeção × mundo da camada.
struct ScenePlane {
    FGTexture texture{};
    u64  sampler = 0;
    Mat4 clipFromLayer = Mat4::identity();
    Vec4 region{};                 ///< px da camada
    f32  opacity = 1.0f;
    f32  viewDepth = 0.0f;         ///< w do centro (ordem do mais longe para o mais perto)
    u32  sourceLayer = ~0u;        ///< índice da camada no snapshot (desfoque por sub-quadro)
    /// Luzes da composição e o mundo da camada (a câmera entra no build).
    PlaneLightBlock light{};
    motion_tile::PeriodicPlane periodic{}; ///< enabled only for a terminal Motion Tile
    raster_extrude::Volume extrusion{};
    /// 3D Shatter de um plano da cena: peças com espessura no mundo (no lugar
    /// do quad). `pieces` 0 = plano normal.
    shatter3d::ScenePieces shatter{};
    /// 1.1.6 Relevo 3D (IA): malha deslocada pela profundidade da IA (no
    /// lugar do quad). `cells` 0 = plano normal.
    depth_relief::Scene relief{};
};

/// Pós do grupo 3D vindo da composição (PostProcessSettings): o que a pessoa
/// escolheu. A resolução do AA/bloom vem da qualidade (HeavyQuality + nível).
struct ScenePost {
    u32  toneMapper = 0;        ///< 0 PBR Neutral, 1 AgX, 2 AgX Punchy, 3 AgX Golden, 4 Uchimura, 5 ACES
    bool bloom = true;
    f32  bloomIntensity = 0.6f; ///< 0..4
    f32  bloomThreshold = 0.0f; ///< 0 = sem limiar (mistura conservadora)
    u32  quality = 0;           ///< Scene3DQuality
    /// 0.4.6: neblina volumétrica com raios de luz (post/volume.frag).
    bool fog = false;
    Vec3 fogColor{0.5f, 0.5f, 0.55f};   ///< linear: a luz ambiente que a neblina espalha
    f32  fogDensity = 0.001f;           ///< por px do mundo (1/distância de 63% de absorção)
    f32  fogRays = 1.0f;                ///< força dos raios do sol (0 = só neblina)
    f32  fogBaseY = 0.0f;               ///< coordenada Y do mundo para a base, em px
    f32  fogHeight = 0.0f;              ///< escala da queda exponencial, em px; 0 = neblina uniforme
    bool ao = true;                     ///< 0.5.1: oclusão ambiente (PostProcessSettings)
    f32  aoStrength = 1.0f;             ///< 0..3
    f32  aoRadius = 0.07f;              ///< fração da altura da tela
    f32  contactShadowStrength = 1.0f;  ///< 0 desliga a marcha curta, 1 = padrão
    /// 1.2.0 F2: traçado de raios (beta) por software — 0 desligado (o
    /// renderizador de sempre), 1 Médio, 2 Alto (PostProcessSettings::rayTracing).
    u32  rayTracing = 0;
    f32  rayTracingGi = 1.0f;           ///< força da luz que rebate, 0..2
    u32  rayTracingVersion = 0;         ///< PostProcessSettings::rayTracingVersion
};

/// 1.2.0 F2 — TRAÇADO DE RAIOS (beta), por software, em todo aparelho:
/// uma SONDA DINÂMICA da cena (6 faces de cubo num atlas 2D, renderizadas da
/// posição da câmera com o PBR de sempre: objetos — também os fora da tela —,
/// luzes, sombras e o céu), com a distância de cada texel até o centro. O pbr_rt.frag marcha
/// raios contra essa profundidade (reflexo, refração e a luz difusa que
/// rebate) e lê a cor no nível de desfoque da rugosidade. Os níveis ficam
/// EMPILHADOS numa textura só (3F × 4F; o nível k começa em v = 1 − 2^−k) e
/// a irradiância do céu estático (para a força do GI) mora em (0,5; 0,5).
/// Os emissivos (até 4) entram também como luzes de área esféricas, sem sombra.
/// Custo por nível: Médio = faces de 128 px, 12 passos de reflexo, 4 direções
/// difusas, até 4 sombras locais com PCSS 8+12; Alto = 256 px, 24 passos, 6
/// direções, PCSS 12+24. Prévia e exportação usam os MESMOS números.
struct RayTracingTier {
    u32 faceSize = 0;          ///< lado de cada face do nível 0 (px); 0 = desligado
    u32 reflectionSteps = 0;
    u32 diffuseDirections = 0;
    u32 diffuseSteps = 0;
    u32 localBlockerTaps = 0;  ///< PCSS das luzes locais (busca de bloqueadores)
    u32 localPcfTaps = 0;
    u32 sunPcfTaps = 0;        ///< piso do PCF da direcional (PCSS sempre ligado)
    u32 sunBlockerTaps = 0;
    u32 aoDirections = 0;      ///< piso do GTAO
    u32 aoSteps = 0;
};
[[nodiscard]] RayTracingTier ray_tracing_tier(u32 mode) noexcept;

/// Chão do grupo 3D (FloorSettings da composição; ver Ground.cpp). Plano
/// horizontal no ponto mais baixo dos modelos ("para cima" = −Y).
struct SceneFloor {
    u32  mode = 0;                    ///< 0 sem chão, 1 visível, 2 só sombra/reflexo (shadow catcher)
    Vec3 color{0.5f, 0.5f, 0.5f};     ///< linear
    f32  roughness = 0.35f;
    f32  reflectivity = 0.5f;         ///< 0 = sem passe de reflexo planar
    f32  contactShadow = 0.8f;
    f32  fade = 6.0f;                 ///< raio do desbotamento (× raio dos modelos)
    f32  wetness = 0.0f;              ///< 0.5.2 chão molhado: quanto vira poça (0..1)
    f32  puddleSize = 260.0f;         ///< tamanho típico das poças (px do mundo)
};

struct SceneFrame {
    SceneCamera camera;
    SceneEnvironment environment;
    ScenePost post;
    SceneFloor floor;
    std::vector<SceneLight> lights;
    /// 0.5.2: soma das luzes AMBIENTES da composição (cor × intensidade, linear).
    /// Ilumina por igual o difuso dos modelos PBR e o chão; com alguma luz
    /// ambiente na cena não entra a luz-chave padrão. Zero = sem luz ambiente.
    Vec3 ambientLight{0, 0, 0};
    /// Luzes das camadas 2D desta cena (sem a luz-chave padrão dos modelos):
    /// o modelo do bloco; cada plano copia e põe o próprio mundo.
    PlaneLightBlock planeLight{};
    SceneShadowSettings shadow;
    std::vector<SceneInstance> instances;
    /// Desfoque de movimento: a cena em K instantes do obturador (câmera,
    /// modelos e pose da animação). Vazio = sem desfoque; o render acumula a
    /// média dos K quadros.
    std::vector<SceneFrame> blurFrames;
    /// Desfoque pelo caminho rápido (vetores). Ligado = `blurFrames` vazio e o
    /// grupo já posado no centro do obturador.
    SceneVelocity velocity;
    /// Índices (no snapshot) das camadas 2D que vivem nesta cena.
    std::vector<u32> planeLayers;
    /// Índices (no snapshot) das camadas de partículas desenhadas DENTRO desta
    /// cena (billboards com teste de profundidade). Só no quadro base; os
    /// subquadros do desfoque usam a lista dele.
    std::vector<u32> particleLayers;
    /// Subquadro do desfoque: deslocamento em quadros do instante do quadro
    /// (0 no quadro base).
    f64 subFrame = 0.0;
};

/// A cena usa um material coberto por CAMADA (0.3.6)? Ela precisa da imagem
/// da camada no MESMO grafo: não entra nas etapas 3D separadas da captura.
[[nodiscard]] inline bool scene_uses_layer_textures(const SceneFrame& f) noexcept {
    for (const SceneInstance& inst : f.instances)
        for (const SceneMaterialTexture& t : inst.materialTextures) if (t.sourceLayer) return true;
    return false;
}

/// Desenho instanciado translúcido no passe da cena (partículas 3D, 8.2):
/// testa a profundidade de modelos e planos e NÃO escreve nela — partícula
/// aditiva não depende de ordem; a normal é desenhada na ordem das instâncias
/// (sem ordenar por profundidade: aproximação documentada em ParticleScene).
struct SceneParticleDraw {
    PipelineHandle pipeline{};
    const void* uniforms = nullptr;   ///< memória do quadro (arena do Renderer)
    u32 uniformBytes = 0;
    u8  push[128]{};
    u32 pushBytes = 0;
    BufferHandle history{};           ///< binding 16 (AUREA_DATA1)
    BufferHandle quad{};              ///< 6 índices u16
    u32 instances = 0;
    /// Partículas 3D do Particular: só vértices, sem buffers (`vertices` > 0).
    u32 vertices = 0;
    // Aurea Particular 8.2 (render/ParticleExtras): dados extras no binding 15
    // (AUREA_DATA), imagem da partícula de textura e a malha instanciada
    // (`meshVertices` > 0: desenho não indexado, vértice = vértice da malha).
    BufferHandle extras{};
    TextureHandle texture{};
    u64 sampler = 0;
    u32 meshVertices = 0;
    /// Chave do pipeline: o build troca amostras (MSAA) e o segundo alvo (MRT)
    /// para os do passe da cena — quem monta a partícula não precisa saber.
    PipelineKey key{};
};

/// Contas do QUADRO inteiro (todas as cenas e subquadros de desfoque): o
/// build zera ao ver um `frameNumber` novo e soma dentro do mesmo quadro.
struct SceneStats {
    u32 drawCalls = 0;           ///< draw_indexed da cor (depois do instancing)
    u32 shadowDrawCalls = 0;     ///< draw_indexed do mapa de sombra
    u32 instancedDraws = 0;      ///< desenhos que juntaram ≥ 2 instâncias
    u32 triangles = 0;
    u32 visiblePrimitives = 0;   ///< primitivas × instâncias que passaram no frustum
    u32 culledPrimitives = 0;    ///< fora do frustum (não desenhadas)
    u32 shadowMapSize = 0;       ///< lado do mapa de sombra usado (0 = sem sombra)
    bool ambientOcclusion = false;   ///< 0.4.6: a GTAO rodou neste quadro
    bool volumetricFog = false;      ///< 0.4.6: a neblina volumétrica rodou neste quadro
    bool screenReflections = false;  ///< 0.4.6: os reflexos de tela (SSR) rodaram neste quadro
    u32 rayTracingProbe = 0;         ///< 1.2.0 F2: lado da face da sonda usada (0 = traçado não rodou)
    u32 rayTracingDraws = 0;         ///< desenhos da sonda (6 faces somadas)
    u32 rayTracingFallbacks = 0;     ///< grupos que pediram o traçado e caíram no renderizador de sempre
    u64 geometryBytes = 0;
    u64 textureBytes = 0;
    u32 morphUploads = 0;       ///< unique deformed primitive streams built this frame
    u64 morphVertices = 0;      ///< vertices actually deformed, shared copies counted once
    u64 morphUploadBytes = 0;   ///< aligned deformed vertex buffers, all scene/blur builds
    u32 jointUploads = 0;       ///< joint-palette buffers written during the GPU submission
    u32 velocityGroups = 0;     ///< groups blurred by the vector (velocity buffer) path
    u32 velocityDraws = 0;      ///< draws of the velocity pass
    u32 pbrPassParts = 0;       ///< 1.1.4: partes do passe PBR dividido por triângulos (0 = inteiro)
};

/// Matriz clip ← vista, perspectiva com Z REVERSO e far infinito: perto → 1,
/// infinito → 0. Precisão de profundidade uniforme em cena grande, e sem
/// plano distante cortando o cenário.
[[nodiscard]] Mat4 reverse_z_perspective(f32 fovY, f32 aspect, f32 nearZ) noexcept;
/// 0.4.6: a projeção da câmera — perspectiva Z reverso ou, na paralela,
/// ortográfica Z reverso (perto = 1, `kOrthoFarZ` = 0, linear).
inline constexpr f32 kOrthoFarZ = 1.0e6f;
[[nodiscard]] Mat4 reverse_z_orthographic(f32 height, f32 aspect, f32 nearZ) noexcept;
[[nodiscard]] Mat4 camera_projection(const SceneCamera& camera, f32 aspect) noexcept;

/// Câmera padrão da composição (quando não há layer de câmera): no eixo
/// central, a uma distância em que o plano Z=0 mapeia 1:1 em pixels — uma
/// layer 3D sem rotação fica no MESMO lugar em que estaria como 2D.
[[nodiscard]] SceneCamera default_camera(u32 compWidth, u32 compHeight) noexcept;

class SceneRenderer {
    struct MorphJob {
        usize inst, node, prim;
        const Primitive* src;
        const std::vector<f32>* weights;
        usize posOffset, shadeOffset;
        Aabb bounds;
        usize owner = 0;
        const deform3d::Stack* deform = nullptr;   ///< "Deformar 3D" da instância
        const Mat4* space = nullptr;               ///< cena do modelo ← vértice (nulo = identidade)
    };

public:
    /// Buffers de upload por build (juntas, morph, instâncias). Cada build pega
    /// um livre, e ele só volta à fila quando a GPU conclui o quadro que o leu
    /// (`defer_until_gpu_done`). Era um anel fixo de 8: o desfoque de movimento
    /// grava até 64 cenas por quadro, e a 9ª sobrescrevia as poses que a 1ª
    /// ainda ia ler — export com desfoque errado e diferente a cada execução.
    struct UploadPool {
        struct Buf { BufferHandle handle{}; usize cap = 0; };
        BufferUsage usage = BufferUsage::Storage;
        usize minBytes = 0;
        const char* name = "";
        std::mutex mutex;                  ///< a devolução pode vir de outra thread (Metal)
        std::vector<Buf> free;
        std::vector<Buf> all;     ///< vivos (livres ou em voo), para o shutdown
        u32 generation = 0;                ///< muda no shutdown/perda do device: devolução velha é descartada
    };

    [[nodiscard]] Status initialize(GPUBackend& gpu, ShaderLibrary& shaders) noexcept;
    void shutdown() noexcept;
    void forget_device() noexcept;

    /// GPU do asset, criada na primeira vez (upload síncrono nesta fase).
    [[nodiscard]] const GpuModel* model(u64 assetKey, const SceneAsset& asset) noexcept;
    /// 1.1.4: algum modelo falhou o upload por memória e espera a nova
    /// tentativa (retryAfterNs): o quadro incompleto ainda se resolve.
    [[nodiscard]] bool model_retry_pending() const noexcept {
        for (const auto& [key, e] : models_) if (!e.model && !e.failed && e.retryAfterNs) return true;
        return false;
    }
    /// Solta modelos que nenhum frame usou nos últimos `idleFrames`.
    void collect(u64 frameNumber, u64 idleFrames = 240) noexcept;
    void release_all() noexcept;
    /// Between completed frames: retire only model resources, without waiting
    /// for environment-building futures or for GPU completion.
    void release_models() noexcept;
    /// Between frames only: free reusable upload storage; busy tickets retain ownership.
    u32 trim_upload_pools() noexcept;
    /// Between frames after the GPU is idle: release environments not used by
    /// the last rendered frame, including caches below the normal LRU budget.
    u32 trim_environment_cache(u64 frameNumber) noexcept;

    /// Monta os passes do grupo: cor (RGBA16F, limpa transparente) e
    /// profundidade (transitória). `outColor` recebe a textura a compor.
    ///
    /// O passe da cena desenha em DOIS alvos (MRT): 0 = 2D de exibição
    /// (planos, partículas, unlit — sai exatamente como no 2D), 1 = a cena em
    /// luz linear HDR. Com MSAA os dois são multiamostrados e transitórios, e
    /// o resolve do fim do passe (no tile) entrega os de 1 amostra. Depois,
    /// o pós do grupo: exposição → bloom → tone map → + 2D → (FXAA). Grupo
    /// só com planos/partículas não tem HDR: um alvo só, sem pós.
    ///
    /// `outDepth` (opcional): profundidade de 1 amostra para quem lê depois
    /// (SSAO/sombra de contato). Com MSAA ela sai do resolve da amostra 0 —
    /// só onde o aparelho tem (`depthResolveSampleZero`); sem, fica inválida
    /// e quem precisa faz um pré-passe de profundidade de 1 amostra.
    /// Can be shared by shutter samples of one scene within one FrameGraph.
    struct ExposureShadow {
        const SceneFrame* source = nullptr;
        FGTexture texture;
        Mat4 matrix;
        Vec4 params, params2;
    private:
        friend class SceneRenderer;
        // The cache is owned by one exposure graph/submission. The upload
        // pool keeps its handles live through that submission's GPU fence.
        const SceneFrame* jointSource = nullptr;
        BufferHandle joints;
        std::vector<u32> jointBase;
        const SceneFrame* morphSource = nullptr;
        BufferHandle morph;
        std::vector<MorphJob> morphJobs;
    };
    [[nodiscard]] bool build(FrameGraph& graph, Arena& arena, const SceneFrame& frame, u32 width, u32 height,
                             u64 frameNumber, FGTexture& outColor, const std::vector<ScenePlane>* planes = nullptr,
                             const SceneParticleDraw* particles = nullptr, u32 particleCount = 0,
                             FGTexture* outDepth = nullptr, FGTexture* outExposureHdr = nullptr,
                             Vec2 previewJitterPixels = {}, ExposureShadow* exposureShadow = nullptr) noexcept;
    /// Complete a linear temporal exposure once, after all geometry samples.
    [[nodiscard]] FGTexture finish_exposure(FrameGraph& graph, const SceneFrame& frame, u32 width, u32 height,
                                            FGTexture display, FGTexture scene, bool bloomHasRadiance = true) noexcept;
    /// O grupo tem luz de cena (modelo, texto 3D, céu)? Sem ela, planos e
    /// partículas vão num alvo só, sem pós.
    [[nodiscard]] static bool wants_hdr(const SceneFrame& frame) noexcept {
        return !frame.instances.empty() || frame.environment.showBackground;
    }
    /// Ordinary planes use direct lights. Only models, the visible sky, the
    /// ground and raster extrusion need the environment maps.
    [[nodiscard]] static bool uses_environment(const SceneFrame& frame,
                                               const std::vector<ScenePlane>* planes = nullptr) noexcept;
    /// AA e pós do quadro (HeavyQuality já com o nível da composição):
    /// amostras pedidas (o aparelho corta), FXAA, bloom (resolução inicial
    /// 1/div e níveis).
    void set_post_quality(u32 msaaSamples, bool fxaa, u32 bloomStartDiv, u32 bloomLevels) noexcept {
        postMsaa_ = std::clamp(msaaSamples, 1u, 8u);
        postFxaa_ = fxaa;
        bloomDiv_ = std::clamp(bloomStartDiv, 1u, 4u);
        bloomLevels_ = std::clamp(bloomLevels, 1u, 8u);
    }
    /// Amostras que o passe da cena usa de fato (pedido ∩ aparelho).
    [[nodiscard]] u32 pass_samples() const noexcept;
    /// Profundidade de campo: amostras do disco por pixel (o preview usa
    /// poucas, o export muitas). 0 = desligada mesmo com a lente pedindo.
    void set_dof_quality(u32 taps) noexcept { dofTaps_ = std::min(taps, 256u); }
    [[nodiscard]] PipelineKey plane_key(bool translucent = false, bool periodic = false, bool extruded = false,
                                        bool shattered = false, bool relief = false) const noexcept;

    /// Pipelines 3D para aquecer junto com os 2D.
    void collect_pipelines(std::vector<PipelineKey>& out) const;

    /// Conjunto de mapas JÁ subidos, por chave de HDRI — o cache que faz dois
    /// objetos com o mesmo ambiente custarem um upload só.
    struct EnvSet {
        TextureHandle irradiance{}, prefiltered{}, brdf{};
        u32 mips = 0;
        u32 specularTier = 0; ///< requested quality, even when the source HDRI is small
        u64 lastFrame = 0;
        u64 bytes = 0;
    };
    /// Troca o ambiente (IBL). Sem chamada, o primeiro grupo 3D usa o estúdio
    /// neutro padrão.
    [[nodiscard]] Status set_environment(const EnvironmentMaps& maps) noexcept;
    [[nodiscard]] Status upload_environment(const EnvironmentMaps& maps, EnvSet& out) noexcept;
    /// Preview polls one bounded CPU job; final rendering waits for its maps.
    /// Only a lower-quality set of the same HDRI may serve as a pending fallback.
    [[nodiscard]] const EnvSet* environment_set(const SceneEnvironment& env, u64 frameNumber, bool wait = true) noexcept;
    void set_environment_wait(bool wait) noexcept { environmentWait_ = wait; }
    /// Exact-capture diagnostics only; never changes environment quality/work.
    bool set_environment_trace(bool enabled) noexcept { const bool old = environmentTrace_; environmentTrace_ = enabled; return old; }
    [[nodiscard]] bool has_environment() const noexcept { return irradiance_.valid(); }
    [[nodiscard]] bool environment_pending() const noexcept { return pendingEnv_.valid() || pendingObjectEnv_.valid(); }
    /// Export e captura usam a qualidade final: esperam o ambiente (ou o geram
    /// agora). O preview não chama — segue sem travar.
    void finish_environment(const SceneEnvironment& env) noexcept;
    /// Poll one final map job, consuming its future only after it is ready.
    /// Ready maps use the existing scene/object GPU caches; no quality fallback.
    [[nodiscard]] Status prepare_environment(const SceneEnvironment& env, u64 frameNumber,
                                              bool object = false) noexcept;
    /// Optional native-test gate, copied into the final CPU job. Its owner must
    /// release/join the job before destroying the context. Null in production.
    void set_environment_prepare_probe(void (*beforeBuild)(void*), void* context) noexcept {
        environmentPrepareProbe_ = beforeBuild; environmentPrepareProbeContext_ = context;
    }
    /// Ambiente atual (0 = estúdio; ~0 = nenhum ainda).
    [[nodiscard]] u64 environment_key() const noexcept { return envKey_; }
    /// Pede o ambiente do quadro: reutiliza seus mapas, ou gera fora da thread
    /// de render. Enquanto espera, usa o céu neutro (nunca o HDRI de outra cena).
    /// Pedir de novo o que já está na GPU não gera nada.
    void request_environment(const SceneEnvironment& env, bool needed) noexcept;
    /// Quantas vezes um ambiente do grupo subiu para a GPU (desde o início).
    [[nodiscard]] u64 environment_uploads() const noexcept { return envUploads_; }
    /// Qualidade do IBL: o preview gera `preview` (fora da thread de render,
    /// troca quando pronto); export/captura (`finish_environment`) esperam o
    /// `final`. O que já está na GPU nunca é rebaixado (o final serve ao
    /// preview). Padrão: especular 256²/fundo 512² e 512²/1024².
    void set_environment_quality(const EnvironmentQuality& preview, const EnvironmentQuality& final) noexcept {
        envPreview_ = preview;
        envFinal_ = final;
    }
    /// Tamanhos do que está na GPU (0 = nada): base do especular e face do fundo.
    [[nodiscard]] u32 environment_specular_size() const noexcept { return prefilteredSize_; }
    [[nodiscard]] u32 environment_background_size() const noexcept { return backgroundSize_; }

    [[nodiscard]] const SceneStats& stats() const noexcept { return stats_; }
    /// Accumulates omitted resources across all groups/subframes of one render.
    /// A fallback may be displayed, but must never become a completed cache entry.
    [[nodiscard]] bool incomplete() const noexcept { return incomplete_; }
    [[nodiscard]] const char* incomplete_file() const noexcept { return incompleteFile_; }
    [[nodiscard]] u32 incomplete_line() const noexcept { return incompleteLine_; }
    /// 0.5.2 (E1): algo ficou de fora e NUNCA vai chegar nesta sessão (modelo
    /// com `failed`): o quadro não é incompleto — é o que a prévia mostra — e
    /// o Renderer passa o aviso adiante (Renderer::take_unavailable).
    [[nodiscard]] bool unavailable() const noexcept { return unavailable_; }
    [[nodiscard]] const char* unavailable_file() const noexcept { return unavailableFile_; }
    [[nodiscard]] u32 unavailable_line() const noexcept { return unavailableLine_; }
    void reset_incomplete() noexcept { incomplete_ = false; unavailable_ = false; }
    /// Qualidade (HeavyQuality): mapa de sombra (256..4096), nível da sombra
    /// (0 BAIXO = PCF 8, 1 MÉDIO = PCF 16, 2 ALTO = PCSS 12+24, 3 ULTRA =
    /// PCSS 16+32) e viés do LOD. O export chama com (4096, 3, 1).
    /// Instancing ligado (padrão). Desligar serve só ao benchmark A/B.
    void set_instancing(bool on) noexcept { instancing_ = on; }
    /// AA do 3D ligado (padrão). Desligar (1 amostra, sem FXAA) serve só ao
    /// A/B de teste e benchmark — a referência "sem AA" das medições.
    void set_antialias(bool on) noexcept { antialias_ = on; }
    [[nodiscard]] bool antialias() const noexcept { return antialias_; }
    /// 1.1.4: teto de triângulos por passe PBR sem MSAA (0 = passe único). O
    /// export de exposição liga para a cena gigante caber em envios separados.
    void set_pass_triangle_split(u64 triangles) noexcept { passTriangleSplit_ = triangles; }
    /// Teto do lado do mapa de sombra deste quadro (4096; 2048 no preview da
    /// classe de memória LOW). A GPU continua mandando por baixo.
    void set_shadow_map_cap(u32 cap) noexcept { shadowCap_ = std::clamp(cap, 256u, 4096u); }
    /// 0.4.6: oclusão ambiente de tela (GTAO). Ligada por padrão; a camada
    /// BAIXO da composição (post.quality 1) desliga sozinha.
    void set_ambient_occlusion(bool on) noexcept { ambientOcclusion_ = on; }
    [[nodiscard]] bool ambient_occlusion() const noexcept { return ambientOcclusion_; }
    void set_ao_quality(u32 directions, u32 steps) noexcept { aoDirections_ = directions; aoSteps_ = steps; }
    /// 0.4.6: reflexos de tela (SSR) nas superfícies lisas. Ligados por padrão.
    void set_screen_reflections(bool on) noexcept { screenReflections_ = on; }
    void set_screen_effect_quality(u32 divisor, u32 reflectionSteps, u32 volumetricSteps) noexcept {
        screenEffectDiv_ = divisor >= 4 ? 4u : 2u;
        reflectionSteps_ = std::clamp(reflectionSteps, 8u, 48u);
        volumetricSteps_ = std::clamp(volumetricSteps, 8u, 40u);
    }
    [[nodiscard]] bool screen_reflections() const noexcept { return screenReflections_; }
    /// 1.2.0 F2: teto do traçado de raios neste aparelho/quadro (0 = nunca,
    /// 1 = no máximo Médio — pouca memória —, 2 = Alto). O Renderer decide.
    void set_ray_tracing_cap(u32 cap) noexcept { rayTracingCap_ = std::min(cap, 2u); }
    [[nodiscard]] u32 ray_tracing_cap() const noexcept { return std::min(rayTracingCap_, rayTracingLimit_); }
    /// Limite fixo por cima do teto do Renderer (a plataforma num aparelho que
    /// não aguenta, ou o teste do fallback): 0 = sempre o renderizador de sempre.
    void set_ray_tracing_limit(u32 limit) noexcept { rayTracingLimit_ = std::min(limit, 2u); }
    void set_quality(u32 shadowMapSize, u32 shadowFilter, f32 lodBias, bool lodHysteresis = true) noexcept {
        lodHysteresis_ = lodHysteresis;
        shadowSize_ = std::clamp(shadowMapSize, 256u, 4096u);
        shadowFilter_ = std::min(shadowFilter, 3u);
        lodBias_ = std::clamp(lodBias, 0.1f, 1.0f);
    }
    [[nodiscard]] u64 resident_bytes() const noexcept;

private:
    struct Entry {
        std::unique_ptr<GpuModel> model;
        u64 lastFrame = 0;
        bool failed = false;
        u64 retryAfterNs = 0;
    };

    [[nodiscard]] PipelineKey key_for(AlphaMode mode, bool doubleSided, bool skinned) const noexcept;
    /// Estado do passe da cena no build corrente (as chaves dependem dele).
    u32  passSamples_ = 1;
    bool passMrt_ = false;
    bool passA2C_ = false;
    u32  postMsaa_ = 4;
    /// Teto de amostras APRENDIDO no aparelho: o driver não criou o pipeline
    /// PBR com mais que isso (PowerVR/GLES antigos com MSAA 4× + MRT). Vale
    /// para preview, captura e export — o export não pode perder o 3D por
    /// pedir mais AA que o preview.
    u32  msaaCap_ = 8;
    bool postFxaa_ = false;
    bool antialias_ = true;
    u64 passTriangleSplit_ = 0;
    u32  bloomDiv_ = 2;
    u32  bloomLevels_ = 6;
    /// Pós do grupo: bloom (cadeia descida/subida), tone map e FXAA. Devolve
    /// a textura final do grupo.
    [[nodiscard]] FGTexture build_post(FrameGraph& graph, const SceneFrame& frame, u32 width, u32 height,
                                       FGTexture display, FGTexture scene, bool bloomHasRadiance) noexcept;
    [[nodiscard]] FGTexture build_fxaa(FrameGraph& graph, u32 width, u32 height, FGTexture src) noexcept;
    /// Motion blur por vetores, ANTES do bloom e do tone map (luz HDR linear,
    /// como a média das amostras da acumulação): bloco com a maior velocidade
    /// (duas passadas separáveis), vizinhança 3×3 e a reconstrução ao longo
    /// dela, com os mesmos pesos na cena e no 2D de exibição (MRT).
    [[nodiscard]] bool build_velocity_reconstruct(FrameGraph& graph, u32 width, u32 height, FGTexture& display,
                                                  FGTexture& scene, FGTexture velocity) noexcept;
    [[nodiscard]] PipelineKey velocity_key(bool skinned, bool doubleSided, bool frontFaceCCW) const noexcept;
    /// Profundidade de campo ANTES do bloom e do tone map (luz HDR linear: o
    /// realce vira bokeh). Dois passes: raio do círculo de confusão por pixel
    /// (da profundidade de 1 amostra) e o gather no disco, que devolve cena e
    /// 2D de exibição desfocados (MRT). Falso = segue sem DOF.
    [[nodiscard]] bool build_dof(FrameGraph& graph, const SceneFrame& frame, u32 width, u32 height,
                                 FGTexture& display, FGTexture& scene, FGTexture depth) noexcept;
    u32 dofTaps_ = 32;
    [[nodiscard]] PipelineKey shadow_key(bool skinned, bool cutout = false) const noexcept;
    /// 0.4.6: pré-passe de profundidade da oclusão ambiente (GTAO), câmera da cena.
    [[nodiscard]] PipelineKey ao_depth_key(bool skinned, bool cutout = false) const noexcept;
    [[nodiscard]] PipelineKey ssr_material_key(bool skinned, bool cutout = false) const noexcept;
    u32 shadowSize_ = 2048;
    u32 shadowCap_ = 4096;      ///< set_shadow_map_cap
    u32 shadowFilter_ = 2;
    bool ambientOcclusion_ = true;   ///< 0.4.6: GTAO (set_ambient_occlusion)
    u32 aoDirections_ = 2, aoSteps_ = 4;   ///< custo do GTAO neste quadro (HeavyQuality)
    bool screenReflections_ = true;  ///< 0.4.6: SSR (set_screen_reflections)
    u32 screenEffectDiv_ = 2, reflectionSteps_ = 24, volumetricSteps_ = 20;
    u32 rayTracingCap_ = 2;          ///< 1.2.0 F2 (set_ray_tracing_cap)
    u32 rayTracingLimit_ = 2;        ///< 1.2.0 F2 (set_ray_tracing_limit)
    f32 lodBias_ = 1.0f;
    bool lodHysteresis_ = true;
    bool instancing_ = true;
    u64 statsFrame_ = ~0ull;
    /// Nível de LOD da última escolha por (camada, nó, primitiva): a troca só
    /// acontece fora de uma faixa de ±15% em volta do limiar (sem "piscar"
    /// quando o tamanho na tela oscila em cima dele).
    struct LodState { u8 level = 0; u64 lastFrame = 0; };
    std::unordered_map<u64, LodState> lodState_;

    GPUBackend* gpu_ = nullptr;
    friend struct SceneUploadPoolTestAccess;
    friend struct SceneEnvironmentJobTestAccess;
    ShaderLibrary* shaders_ = nullptr;
    std::unordered_map<u64, Entry> models_;
    // Um buffer mapeado por chamada de build: matrizes de junta, vértices de
    // morph deformados na CPU (posição + shading) e instâncias (mat4 do mundo
    // + normais para o PBR e luz ← local para a sombra).
    std::shared_ptr<UploadPool> jointPool_ = make_upload_pool(BufferUsage::Storage, 64 * sizeof(Mat4), "3d-juntas");
    std::shared_ptr<UploadPool> morphPool_ = make_upload_pool(BufferUsage::Vertex, 0, "3d-morph");
    std::shared_ptr<UploadPool> instPool_ = make_upload_pool(BufferUsage::Storage, 64 * sizeof(Mat4), "3d-instancias");
    static std::shared_ptr<UploadPool> make_upload_pool(BufferUsage usage, usize minBytes, const char* name);
    /// Buffer de upload mapeável com ≥ `bytes`, devolvido ao pool quando a GPU
    /// concluir o quadro em gravação. Inválido = sem memória de GPU.
    [[nodiscard]] BufferHandle take_upload(const std::shared_ptr<UploadPool>& pool, usize bytes) noexcept;
    /// Destrói (ou, com o device perdido, só esquece) os buffers dos pools.
    void drop_upload_pools(bool destroy) noexcept;
    TextureHandle white_{}, flatNormal_{}, black_{}, envCube_{}, brdfLut_{};
    TextureHandle irradiance_{}, prefiltered_{}, iblLut_{}, background_{};
    u32 prefilteredMips_ = 1;
    u32 prefilteredSize_ = 0, backgroundSize_ = 0;
    EnvironmentQuality envPreview_ = EnvironmentQuality::preview();
    EnvironmentQuality envFinal_ = EnvironmentQuality::final_quality();
    /// Qualidade PEDIDA do que está na GPU e do que está sendo gerado (tetos
    /// do especular e do fundo; 0 = sem fundo). Decide se um pedido já está
    /// atendido sem depender do tamanho real (um HDRI pequeno gera menos).
    u32 envSpecTier_ = 0, envBgTier_ = 0, pendingSpecTier_ = 0, pendingBgTier_ = 0;
    /// Estúdio padrão sendo gerado numa thread de fundo (~0,3 s no desktop):
    /// o primeiro quadro 3D não espera; usa o céu analítico até ficar pronto.
    std::future<EnvironmentMaps> pendingEnv_;
    // The copy captured by this job owns its HDRI pixels. Never replace a live
    // std::async future during preview: its destructor would wait on render.
    std::future<EnvironmentMaps> pendingObjectEnv_;
    u64 pendingObjectKey_ = ~0ull;
    u32 pendingObjectSpecTier_ = 0;
    bool environmentWait_ = false;
    bool environmentTrace_ = false;
    void (*environmentPrepareProbe_)(void*) = nullptr;
    void* environmentPrepareProbeContext_ = nullptr;
    void poll_object_environment(u64 frameNumber, bool wait) noexcept;
    bool envRequested_ = false;
    u64 envKey_ = ~0ull;       ///< o que está na GPU
    u64 pendingKey_ = ~0ull;   ///< o que está sendo gerado
    u64 envUploads_ = 0;
    u64 environmentBytes_ = 0;
    // A frame may contain several precompositions with different HDRIs. Keep
    // their maps alive until every pass that captured them has been submitted.
    struct CachedSceneEnvironment {
        u64 key = ~0ull, lastFrame = 0;
        TextureHandle irradiance{}, prefiltered{}, brdf{}, background{};
        u32 mips = 1, specularSize = 0, backgroundSize = 0;
        u32 specularTier = 0, backgroundTier = 0;
        u64 bytes = 0;
    };
    std::vector<CachedSceneEnvironment> sceneEnvironments_;
    u64 envLastFrame_ = 0;
    [[nodiscard]] CachedSceneEnvironment current_environment() const noexcept;
    void use_environment(const CachedSceneEnvironment& env) noexcept;
    bool restore_environment(u64 key) noexcept;
    void trim_scene_environments(u64 frameNumber) noexcept;
    SamplerHandle cubeSampler_{};
    /// Sampler da textura trocada (repete, mips lineares, anisotropia).
    SamplerHandle swapSampler_{};
    void release_environment() noexcept;
    /// Conjuntos por HDRI: um upload por asset, compartilhado pelos objetos.
    /// Teto pequeno — cada conjunto é um cubemap com mips.
    static constexpr usize kMaxEnvSets = 4;
    std::vector<std::pair<u64, EnvSet>> envSets_;
    usize envSetFrame_ = 0;
    SceneStats stats_{};
    bool incomplete_ = false;
    const char* incompleteFile_ = nullptr;
    u32 incompleteLine_ = 0;
    void mark_incomplete(const char* file, u32 line) noexcept { incomplete_ = true; incompleteFile_ = file; incompleteLine_ = line; }
    bool unavailable_ = false;
    const char* unavailableFile_ = nullptr;
    u32 unavailableLine_ = 0;
    void mark_unavailable(const char* file, u32 line) noexcept { unavailable_ = true; unavailableFile_ = file; unavailableLine_ = line; }
};

} // namespace aurea::scene3d
