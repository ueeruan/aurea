// =============================================================================
//  Aurea / render / Renderer.hpp
//
//  Compositor + renderer: do modelo (composição num instante) aos pixels.
//
//  DUAS FASES, com o lock do modelo no meio:
//
//   prepare()   SOB o lock. Lê a composição NA ORDEM DO CORE (a ordem da
//               timeline É a ordem de composição — não existe outra lista),
//               avalia transform e parâmetros no instante, pega o frame de
//               vídeo de cada layer no cache da fonte, planeja os efeitos.
//               Tudo o que o frame precisa sai daqui COPIADO num snapshot.
//
//   render()    SEM o lock. Monta o FrameGraph a partir do snapshot, executa na
//               GPU e apresenta. A UI pode editar o projeto enquanto a GPU
//               trabalha, sem corrida.
//
//  O MESMO render serve ao preview (saída no swapchain, resolução adaptativa) e
//  ao export/testes (saída numa textura, resolução cheia). Não existe um
//  segundo renderer para o export.
// =============================================================================
#pragma once

#include "aurea/core/Time.hpp"
#include "aurea/render/ShutterPlan.hpp"
#include "aurea/ai/DepthMapService.hpp"
namespace aurea::ai { class RotoService; struct RotoStroke; class BgRemoveService; class BgMatteStore; }
#include "aurea/effects/EffectGraph.hpp"
#include "aurea/effects/CubeLut.hpp"
#include "aurea/media/MediaManager.hpp"
#include "aurea/memory/Arena.hpp"
#include "aurea/render/FrameGraph.hpp"
#include "aurea/render/HeavyQuality.hpp"
#include "aurea/render/PreviewCachePolicy.hpp"
#include "aurea/render/ParticleExtras.hpp"
#include "aurea/render/ParticleScene.hpp"
#include "aurea/render/RenderScheduler.hpp"
#include "aurea/render/ShaderLibrary.hpp"
#include "aurea/render/TemporalReconstruction.hpp"
#include "aurea/scene3d/SceneRenderer.hpp"
#include "aurea/scene3d/Animation.hpp"
#include "aurea/timeline/Composition.hpp"
#include "aurea/timeline/CutTransition.hpp"

#include <atomic>
#include <array>
#include <limits>
#include <memory>
#include <map>
#include <mutex>
#include <span>
#include <unordered_map>
#include <vector>

namespace aurea {
namespace plugins { class SimulationCache; }

class Project;
class NeuralRetime;
namespace audio { class AudioBlockCache; class MixState; }

struct ImageBacking;

/// Pixels de uma imagem importada (RGBA8, sRGB, alfa reto).
struct ImagePixels {
    u32 width = 0;
    u32 height = 0;
    std::vector<u8> rgba;
    /// Saída do `imageLoader`: a orientação EXIF do arquivo (1..8; 1 = normal).
    /// Os pixels vêm CRUS; quem gira é o motor (image::reopen_pixels), e só
    /// nos assets importados depois da correção (Asset::profile.profile ==
    /// image::kDisplayOriented). Projetos antigos reabrem com os pixels crus de
    /// sempre: a geometria gravada é essa.
    u8 orientation = 1;
    /// Foto do projeto que volta do arquivo (ImageCache.hpp): aqui só o tamanho
    /// vale e `rgba` fica VAZIO; os pixels saem de `image_pixels(header, wait)`.
    std::shared_ptr<ImageBacking> backing;
};

// -----------------------------------------------------------------------------
// PRÉVIA ANIMADA DE EFEITO (docs/diagnostico/efeitos-imagem-feed.md §3.2)
//
// N quadros (12..16) do efeito real sobre uma CENA-FONTE nossa, variando o
// tempo local, o progresso do clipe e o parâmetro principal. Cenas: a foto de
// amostra do app, a cartela procedural (shader) e duas cenas geradas por código
// na CPU (formas coloridas em movimento; ambiente escuro de baixa luz) — 0 byte
// de asset. Para efeito de tempo a fonte ANDA entre os quadros.
// -----------------------------------------------------------------------------
enum class EffectPreviewScene : u32 {
    Photo = 0,     ///< a foto de amostra (sem foto: a cartela)
    Plate = 1,     ///< a cartela procedural (effects/preview_plate.frag)
    Shapes = 2,    ///< formas coloridas em movimento (CPU)
    LowLight = 3,  ///< cena escura, de baixa luz, com uma luz que passeia (CPU)
};
inline constexpr u32 kEffectPreviewSceneCount = 4;
inline constexpr u32 kEffectPreviewSequenceMinFrames = 12;
inline constexpr u32 kEffectPreviewSequenceMaxFrames = 16;
/// Quadros da linha do tempo (a 30 qps) entre dois quadros da prévia: 16
/// quadros cobrem ~1 s de efeito, e a UI toca a ~15 qps.
inline constexpr i64 kEffectPreviewSequenceStep = 2;

struct EffectPreviewSequenceInfo {
    u32 frames = 0;
    bool moving = false;    ///< a fonte anda entre os quadros
    bool temporal = false;  ///< efeito de tempo (resultado montado sobre a fonte que anda)
    i32 sweepParam = -1;    ///< parâmetro varrido (-1 = nenhum)
};

/// O que foi preparado para uma sequência (as fontes da CPU já capturadas).
struct EffectThumbTuning;   // src/render/EffectThumbnails.hpp

struct EffectPreviewSequence {
    EffectTypeId type = 0;
    u32 width = 0, height = 0, frames = 0;
    EffectPreviewScene scene = EffectPreviewScene::Photo;
    EffectPreviewSequenceInfo info;
    /// Foto/cartela capturada com folga (RGBA8 sRGB) para a fonte andar por
    /// recorte; vazia = cena procedural ou fonte parada (caminho da foto).
    std::vector<u8> base;
    u32 baseW = 0, baseH = 0;
    std::vector<ParamValue> values;   ///< valores de demonstração (efeitos de tempo)
    bool effectOnly = false;          ///< o quadro inteiro é o depois (1.1.5: o que o app mostra)
    const EffectThumbTuning* tuning = nullptr;   ///< cena/valores próprios (só a cena Photo do app)
    std::vector<u8> still;            ///< a cena própria, parada (RGBA8 sRGB)
};

class ParameterRegistry;
struct EffectInstance;
/// A VARREDURA da sequência: todo parâmetro numérico, animável e visível cujo
/// valor de demonstração difere do padrão anda junto, do padrão (s = 0) até o
/// de demonstração (s = 1) — o efeito "entrando". Semente, liga/desliga e
/// listas ficam no valor de demonstração. `sweep_param` = o primeiro varrido
/// (-1 = nenhum: o efeito já aparece com os padrões).
[[nodiscard]] i32 effect_preview_sweep_param(const ParameterRegistry& params, const EffectInstance& instance,
                                             const std::vector<ParamValue>& demo) noexcept;
void effect_preview_apply_sweep(const ParameterRegistry& params, const EffectInstance& instance,
                                std::vector<ParamValue>& values, f32 s) noexcept;
/// Cena procedural da CPU (Shapes, LowLight) no instante `t` (quadros a 30 qps),
/// periódica em `period` quadros. RGBA8 sRGB opaco, `w`×`h`.
void effect_preview_procedural_scene(EffectPreviewScene scene, u32 w, u32 h, f64 t, f64 period,
                                     std::vector<u8>& out) noexcept;

/// Origem da imagem de uma layer neste frame.
class Composition;
struct Layer;
/// Matriz composição ← camada no instante, com a cadeia de pais (3D quando a
/// camada ou um pai vive no espaço 3D). O MESMO cálculo do renderer.
[[nodiscard]] Mat4 layer_world_matrix(const Composition& comp, const Layer& l, FrameIndex time) noexcept;
/// Composição ← camada como o renderer desenha: igual a `layer_world_matrix`
/// no 2D; no espaço 3D, já com a câmera e a perspectiva (dividir por w).
[[nodiscard]] Mat4 layer_comp_matrix(const Composition& comp, const Layer& l, FrameIndex time, bool* perspective = nullptr) noexcept;
/// Composição (px) ← mundo 3D: a câmera ativa da composição no instante.
[[nodiscard]] Mat4 comp_view_projection(const Composition& comp, FrameIndex time) noexcept;
/// A camada (ou um pai) vive no espaço 3D no instante? (a mesma regra do render)
[[nodiscard]] bool wants_layer_3d(const Composition& comp, const Layer& l, FrameIndex time) noexcept;
/// Mundo 3D da camada com a cadeia de pais (o mesmo dos modelos/luzes).
[[nodiscard]] Mat4 layer_world_3d(const Composition& comp, const Layer& l, FrameIndex time) noexcept;
/// 0.5.2 "Prender a um osso": a cadeia de pais (layer_world_3d e o render) lê
/// a pose do modelo pai por este acesso, aberto na thread enquanto o objeto
/// vive. Renderer::prepare abre o dele; consultas fora do render (UI, testes)
/// abrem o seu com os modelos já travados. Sem acesso aberto, a camada presa
/// segue o modelo inteiro. Aninhável: vale o de fora.
class BoneAttachScope {
public:
    using Lookup = std::shared_ptr<const scene3d::SceneAsset> (*)(void* ctx, AssetId id);
    BoneAttachScope(Lookup fn, void* ctx) noexcept;
    ~BoneAttachScope();
    BoneAttachScope(const BoneAttachScope&) = delete;
    BoneAttachScope& operator=(const BoneAttachScope&) = delete;
private:
    void* state_ = nullptr;
};
/// FOV vertical (graus) de uma camada de câmera no instante LOCAL: a trilha de
/// distância focal (mm) manda quando tem keyframe; senão a de FOV; senão o
/// valor parado. É a MESMA conta da projeção do render (preview e export).
[[nodiscard]] f32 camera_fov_deg_at(const Layer& camera, f64 localFrame) noexcept;
/// Foco por toque (Pick Focus): o ponto do mundo da superfície 3D mais perto
/// sob o ponto (px da composição), visto pela câmera ativa. Raio na CPU contra
/// os triângulos dos modelos na pose do quadro (skin incluída). Falso = nada.
[[nodiscard]] bool pick_scene_point(const Composition& comp, FrameIndex time, f32 compX, f32 compY,
                                    std::shared_ptr<const scene3d::SceneAsset> (*lookup)(void* ctx, AssetId id),
                                    void* ctx, Vec3& outWorld) noexcept;

/// A câmera ativa da composição no instante (a mesma do render/export).
[[nodiscard]] scene3d::SceneCamera comp_camera(const Composition& comp, FrameIndex time, u32 w, u32 h) noexcept;
/// Raio do mundo sob o ponto (px da composição) visto por `cam` — a MESMA
/// conta da projeção do render (enquadramento da fonte rastreada incluído).
[[nodiscard]] bool scene_ray(const scene3d::SceneCamera& cam, u32 width, u32 height, f32 compX, f32 compY,
                             Vec3& origin, Vec3& dir) noexcept;
/// Raio × triângulos do modelo da camada na pose do quadro. `best` (distância
/// ao longo do raio) só diminui; verdadeiro = acertou antes de `best`.
[[nodiscard]] bool ray_hits_model_layer(const Composition& comp, const Layer& l, FrameIndex time,
                                        const scene3d::SceneAsset& asset, Vec3 origin, Vec3 dir, f32& best) noexcept;

/// Um glifo na GPU (std430, espelho de shaders/text/glyph.vert).
struct GlyphInstance {
    Vec4 rect;     ///< x0 y0 x1 y1, px da layer
    Vec4 uv;
    Vec4 fill;     ///< linear, alfa
    Vec4 stroke;   ///< linear, alfa
    Mat4 xform = Mat4::identity();   ///< px da layer (Z = profundidade por caractere)
    Vec4 misc;     ///< recorte do miolo do contorno (1 - alfa do preenchimento), _, k, largura do contorno (px da layer)
    Vec4 extra;    ///< desfoque (px), _, _, _
};
static_assert(sizeof(GlyphInstance) == 160, "layout std430 do glifo");

/// 1.2.0 — controles do Retime óptico e do Motion Blur por vetores (os
/// efeitos com os mesmos controles dos plugins de retime e de desfoque por
/// vetores). Padrão = o comportamento de antes deles.
struct FlowControls {
    /// Quadro intermediário: 0 mistura, 1 o mais próximo deformado, 2 mistura
    /// ponderada pelo movimento (menos "pulsação" de foco entre os quadros reais).
    u8  interp = 0;
    /// Alcance máximo do vetor (Sensibilidade): px do nível base; 0 = sem limite.
    f32 reach = 0.0f;
    /// Mistura inteligente: a origem que sai do quadro (panorâmica, zoom) usa só
    /// o outro lado, sem esticar a borda.
    bool smart = false;
    /// Preparo da imagem do rastreio: 0 nenhum (curva perceptual, a de sempre),
    /// 1 realçar contraste/borda, 2 realçar gama (fonte linear).
    u8  prep = 0;
    /// Rastrear RGB+A: o alfa entra no rastreio (recortes, CG com máscara).
    bool rgba = false;
    /// Motion Blur por vetores › Rastrear: quadro anterior. O par da fonte é
    /// anterior → atual: o quadro mostrado é o B e o desfoque lê o campo BA.
    bool backward = false;
    /// Deformação pura (o jeito dos plugins de retime): os dois quadros sempre
    /// deformados pelos vetores e misturados pelo tempo, sem cair na mistura
    /// no lugar onde a cor não confere (fantasma). Liso e "líquido".
    bool pure = false;
    /// 1.2.0.1: prévia tocando — a deformação pura lê o vetor do próprio ponto
    /// (sem a média 3×3 da vizinhança). ~10× menos leituras por pixel; o export
    /// e a prévia parada nunca ligam. O Retime óptico congelava a prévia.
    bool draft = false;
    [[nodiscard]] bool operator==(const FlowControls&) const noexcept = default;
};

struct LayerSource {
    /// Adjustment: camada de ajuste — sem fonte; os efeitos dela (plano no
    /// mesmo índice) leem a composição acumulada abaixo dela.
    enum class Kind : u8 { None = 0, Video, Image, Solid, Scene3D, Shape, Nested, Particles, Text, Adjustment, Vector };
    Kind kind = Kind::None;

    /// RGB NO TEMPO (Fase 7.3 §25): a MESMA camada, em até três instantes, um
    /// por canal de cor. Vazio (`channelCount == 0`) = o caminho normal, uma
    /// fonte só.
    ///
    /// Mora aqui, e não no acúmulo de amostras do desfoque de movimento,
    /// porque só o `prepare` fala com o decoder — e é o decoder que decide se
    /// o quadro daquele instante existe. O desfoque varia a MATRIZ, o RGB no
    /// tempo varia a FONTE; são coisas diferentes.
    struct ChannelFrame {
        FrameRef frame;
        Vec3     mask{0, 0, 0};
    };
    static constexpr u32 kMaxChannelFrames = 3;
    ChannelFrame channel[kMaxChannelFrames];
    u32 channelCount = 0;
    u32  width = 0;          ///< tamanho natural da layer (px)
    u32  height = 0;

    // Temporal source checkouts may share one decoder and raw upload for the same media frame.
    u64 videoCacheKey = 0;
    // Vídeo
    FrameRef frame;
    bool     frameExact = false;
    /// Mistura de quadros: o quadro seguinte da fonte e o peso dele (0..1).
    /// Detectar movimento: a MESMA fonte no instante t − atraso (quadros da
    /// timeline). Vazio = sem o efeito, ou a camada não tem passado.
    FrameRef historyFrame;
    FrameRef frameB;
    f32      blendT = 0.0f;
    u8       blendMode = 0;   ///< 1 mistura, 2 optical flow
    /// Desfoque vetorial: fração do quadro que o obturador cobre (0 = não).
    f32      vectorBlur = 0.0f;
    /// Lado maior da base do optical flow (px; 0 = o padrão). O Retime óptico e
    /// o Motion Blur por vetores pedem mais (ou menos) detalhe nos vetores.
    f32      flowBase = 0.0f;
    /// 1.0.3: qualidade dos vetores (0 rápida, 1 boa, 2 melhor, 3 neural) e
    /// o controle Fantasma (0) ↔ Deformação (1) do quadro intermediário.
    u8       flowQuality = 1;
    f32      flowBias = 0.5f;
    /// 1.2.0 (Retime óptico / Motion Blur por vetores): os controles do
    /// rastreio e do quadro intermediário (FlowControls, padrão = antes).
    FlowControls flowCtl{};

    // Imagem
    AssetId  image{};
    const ImagePixels* pixels = nullptr;   ///< só usado no prepare

    // Cor sólida (shape retangular), linear
    Vec4     solid{};

    // Grupo 3D: índice em FrameSnapshot::scenes
    u32      sceneGroup = 0;

    // Pré-composição: índice em FrameSnapshot::nested
    u32      nestedIndex = 0;
    /// Pré-composição com efeito de TEMPO (RGB no tempo, Detectar movimento):
    /// a filha renderizada em OUTROS instantes, índices em `FrameSnapshot::nested`
    /// (~0u = ausente). Sem elas, todo "passado" era o quadro de agora — o
    /// detector dava preto e o RGB no tempo sumia (beta 2140).
    u32      nestedChannel[3] = {~0u, ~0u, ~0u};
    u32      nestedHistory = ~0u;

    // Texto (GPU): glifos em FrameSnapshot::glyphs. Com desfoque de movimento
    // por letra, `glyphSets` conjuntos seguidos (um por instante do obturador).
    u32      glyphFirst = 0;
    u32      glyphCount = 0;
    u32      glyphSets = 1;
    /// v72, mistura entre caracteres (TextData::interCharBlend): 0 = Normal (um
    /// desenho só). Senão cada glifo de [glyphBlendFrom, glyphCount) do conjunto
    /// entra sobre os anteriores com este BlendMode (fundo e sombra vêm antes, normais).
    u16      glyphBlend = 0;
    u32      glyphBlendFrom = 0;
    Vec4     textPersp{0, 0, 0, 0};   ///< cx, cy da layer, distância focal (px) para o 3D por caractere
    /// 0.5.2: a imagem da galeria do preenchimento com textura (u_texfill do
    /// glyph.frag); nula = textura procedural ou cor lisa.
    TextureHandle textFillImage{};

    // Partículas (Aurea Particular): o bloco de parâmetros do shader, nº de
    // instâncias e blend. O bloco cresceu de 7 para 20 vec4 quando o sistema
    // deixou de ser três presets fixos e virou sistema parametrizável —
    // emissor, física, rastro, aux e colisão precisam caber.
    static constexpr u32 kParticleBlocks = 20;
    Vec4     particleBlock[kParticleBlocks]{};
    u32      particleSlots = 0;      ///< primárias (o aux multiplica por 1+n)
    bool     particleAdditive = true;
    /// Aurea Particular 8.2: cabeçalho do quadro + pontos/malha da fonte
    /// (render/ParticleExtras.hpp). Nulo = nada além do bloco (o shader não
    /// lê o storage buffer — o caminho de antes).
    std::shared_ptr<const particles::FrameData> particleExtras;

    // Forma vetorial (SDF): tipo, canto, pontas, raio interno, preenchida,
    // cores lineares pré-multiplicadas, largura do contorno (px).
    u32      shapeType = 0;
    Vec4     shapeParams{};      ///< canto, pontas, raio interno, preenchida
    Vec4     shapeFill{};
    Vec4     shapeStroke{};
    f32      shapeStrokeWidth = 0.0f;
    /// Parâmetros das formas paramétricas (shape::SdfParams: profundidade,
    /// ponta, espessura em yzw; abertura, ponta da seta, haste, amplitude; fases do blob).
    Vec4     shapeExtra{};
    Vec4     shapeMore{};
    Vec4     shapeBlob{};
    // Omega aparência (P1-4): degradê do preenchimento (shape.frag `grad*`).
    Vec4     shapeGrad0{};        ///< cor do início, linear pré-multiplicada
    Vec4     shapeGrad1{};        ///< cor do fim
    Vec4     shapeGradPoints{};   ///< xy início, zw fim (relativos à caixa, 0..1)
    Vec4     shapeGradInfo{};     ///< x = 0 sem degradê, 1 linear, 2 radial, 3 angular

    // Camada vetorial: triângulos em FrameSnapshot::vec (2 vec4 por vértice,
    // a partir de `vecFirst`) e as tintas logo depois (`paintFirst`, em vec4).
    u32      vecFirst = 0;
    u32      vecCount = 0;       ///< vértices
    u32      paintFirst = 0;

    // Rig 2D (imagem): triângulos deformados em FrameSnapshot::vec (1 vec4 por
    // vértice: posição na textura da camada, uv na imagem) a partir de
    // `rigFirst`. A textura da camada é a caixa da pose; a imagem tem o tamanho
    // original `rigImageW × rigImageH`.
    u32      rigFirst = 0;
    u32      rigCount = 0;       ///< vértices (3 por triângulo); 0 = sem rig
    u32      rigImageW = 0, rigImageH = 0;
};

struct RenderLayer {
    LayerId     id{};
    u64         renderEpoch = 0;   ///< Layer::renderEpoch (cache de efeitos da prévia)
    LayerSource source;
    Mat4        compFromLayer = Mat4::identity();
    f32         opacity = 1.0f;
    BlendMode   blend = BlendMode::Normal;
    /// Preservar transparência (Layer::preserveTransparency): entra como
    /// source-atop sobre tudo o que já foi composto abaixo.
    bool        preserveAlpha = false;
    /// AE layers: filtro da camada na composição (0 bilinear, 1 vizinho mais
    /// próximo = Rascunho na prévia, 2 bicúbica = amostragem bicúbica em Melhor).
    u8          sampleFilter = 0;
    f32         texelScale = 1.0f;
    /// Desfoque de movimento: composição ← camada em cada amostra do
    /// obturador. Vazio = sem desfoque (ou camada parada no intervalo).
    std::vector<Mat4> blurMatrices;
    Mat4 blurSourceTransform = Mat4::identity();
    bool blurIncludesFold = false;   ///< as amostras já trazem o Transform dobrado de cada instante
    /// Amostras temporais genéricas (eco, RGB no tempo): matriz, peso e
    /// máscara de canal (0 = todos). Com elas, o desfoque fica de fora.
    /// `time`: instante da composição da amostra; `nested`: a pré-composição
    /// renderizada nesse instante (~0u = a mesma fonte da camada). Eco numa
    /// pré-composição precisa do CONTEÚDO de antes, não só da posição de antes.
    /// TimeSlice: `slice` = (dx, dy, índice, número de faixas) — w = 0 fora do
    /// TimeSlice. Em vídeo, `sourceUs` é o instante da fonte da faixa e
    /// `frame` o quadro decodificado dele (vazio = já está no cache da GPU).
    /// `content` (Tempo amplo): como a faixa do TimeSlice, a amostra traz o
    /// conteúdo do SEU instante, mas cobre a camada inteira (sem recorte).
    /// `displace` (Deslocamento no tempo, 0.4.5): x = 1 liga; y = mapa (0 camada
    /// do mapa, 1 a própria camada, 2..4 degradê horizontal/vertical/radial),
    /// z = inverter, w = suavizar. A amostra é o NÍVEL `slice.z` de `slice.w`;
    /// o peso de cada pixel sai do mapa no shader (composite/time_displace.frag).
    struct TemporalSample {
        Mat4 m; f32 weight = 1.0f; Vec3 mask{0, 0, 0}; f64 time = 0.0; u32 nested = ~0u;
        Vec4 slice{0, 0, 0, 0}; i64 sourceUs = -1; FrameRef frame;
        bool content = false;
        Vec4 displace{0, 0, 0, 0};
        /// Eco e rastro (AE 2026): como as amostras se juntam — 0 somar (o de
        /// sempre), 1 máximo, 2 mínimo, 3 tela, 4 compor atrás, 5 compor na
        /// frente, 6 mesclar (média). Só as amostras do eco o preenchem.
        u8 echoOp = 0;
    };
    /// As amostras trazem o conteúdo de cada instante (TimeSlice, Tempo amplo).
    [[nodiscard]] bool per_sample_content() const noexcept {
        return !temporal.empty() && (temporal.front().slice.w > 0.0f || temporal.front().content);
    }
    std::vector<TemporalSample> temporal;
    /// Deslocamento no tempo com "Camada do mapa": a camada lida como mapa
    /// (desenhada antes, como o mapa do Mapa de deslocamento). 0 = nenhuma.
    u64 timeDisplaceMap = 0;
    /// APRIMORAR (temporal, 0.3.0): a FONTE da camada noutros quadros (±1..±3
    /// quadros da fonte), que a cadeia de efeitos recebe como vizinhos
    /// (`LayerImage::neighbors`). Vídeo: `sourceUs` e o quadro decodificado
    /// (vazio = já convertido no cache das faixas, ou ainda a caminho);
    /// pré-composição e camada de ajuste: a filha / o fundo re-renderizado
    /// naquele instante (`nested`). Vazio = sem o efeito ou fonte parada.
    struct NeighborSample {
        i32 offset = 0;          ///< quadros da fonte (o sinal diz o lado)
        f64 time = 0.0;          ///< instante da composição (pré-composição/ajuste)
        i64 sourceUs = -1;       ///< vídeo: o instante da fonte
        FrameRef frame;          ///< vídeo: o quadro a converter (exato ou aproximado)
        u32 nested = ~0u;        ///< índice em FrameSnapshot::nested
        bool approximate = false;///< prévia: o quadro exato ainda não chegou
    };
    std::vector<NeighborSample> neighbors;
    /// Camada 2D no espaço 3D que vive dentro de um grupo de cena (desenhada
    /// com profundidade pelo grupo, não na composição): índice do grupo, ou −1.
    i32 planeGroup = -1;
    /// Plano na cena: mundo (px) ← px da camada (a normal e a posição que as
    /// luzes da composição iluminam).
    Mat4 worldFromLayer = Mat4::identity();
    /// Layer::acceptsLights: só então o plano recebe as luzes da composição.
    bool acceptsLights = false;
    /// Máscaras (render/MaskRaster.hpp): bloco em FrameSnapshot::maskData a
    /// partir de `maskFirst`, `maskCount` ativas, cobertura inicial e a chave
    /// do bloco (cache da cobertura).
    u32 maskFirst = 0;
    u32 maskCount = 0;
    f32 maskStart = 0.0f;
    u64 maskKey = 0;
    Mat4 maskFromSource = Mat4::identity();
    /// Track matte: esta camada aparece através da matte `matteIndex` (índice
    /// neste snapshot; −1 = matte ausente no instante).
    MatteMode matteMode = MatteMode::None;
    u64  matteId = 0;          ///< id (com sal da pré-composição) da matte
    i32  matteIndex = -1;
    /// Usada como matte por outra camada: não desenha por conta própria.
    bool matteOnly = false;
    /// COPIAR FUNDO: a metade "janela" da camada (fonte, máscaras, track matte
    /// e os efeitos antes do Copiar fundo). Não desenha: vira o alfa/luma que
    /// recorta a metade "fundo" (`windowIndex` aponta para ela daqui).
    bool windowOnly = false;
    /// COPIAR FUNDO: na metade "fundo" (uma camada de ajuste de tudo abaixo com
    /// os efeitos depois do Copiar fundo), o índice da janela neste snapshot
    /// (−1 = camada de ajuste comum), o modo do mask/track_matte.frag (1 alfa,
    /// 2 alfa invertido, 3 luma, 4 luma invertida) e quanto da cor da própria
    /// camada volta por cima do resultado (0..1).
    i32  windowIndex = -1;
    u8   windowMode = 1;
    f32  windowLayerMix = 0.0f;
    /// Folha de partículas 3D desenhada dentro da cena 3D (o efeito único do plano
    /// desta camada, ver `Effect::scene_draw`): a composição a pula.
    bool effectInScene = false;
    /// COPIAR FUNDO no plano da camada: o fundo vai para a caixa da camada (com a
    /// margem que os efeitos leem) e os efeitos rodam ali, como numa camada comum.
    /// O centro, o ruído e a escala andam com ela. `windowFromLocal` = px desse
    /// plano → px da composição; a caixa mede `windowLocalW` × `windowLocalH`.
    bool windowLocal = false;
    Mat4 windowFromLocal = Mat4::identity();
    f32  windowLocalW = 0.0f;
    f32  windowLocalH = 0.0f;
    /// MÁSCARA DE RECORTE neste instante: id (com sal) da base que recorta
    /// esta camada (0 = não recortada). A base é a camada de baixo na pilha
    /// das que existem no instante (ver `Layer::clipToBelow`).
    u64  clipBase = 0;
    /// Esta camada é a base de recortadas neste instante: ela e as de cima
    /// viram um grupo isolado, composto na cena com a mistura dela.
    bool clipParent = false;
    /// Camada de ajuste: 0 = vale para tudo abaixo, 1 = só para a camada logo
    /// abaixo (um grupo conta como uma camada), 2 = só as de `adjustTargets`.
    u8   adjustScope = 0;
    std::vector<u64> adjustTargets;   ///< escopo 2: ids (com sal) das camadas escolhidas
    cut_transition::Sample cutTransition{};  ///< optical cut over the accumulated backdrop
    /// Camada de ajuste com efeito de TEMPO (Eco, RGB no tempo, Posterizar,
    /// Low FPS, Remapear tempo, Retime óptico / Motion Blur por vetores, Detectar movimento,
    /// Datamosh...): a entrada dela é a composição abaixo, e o passado dessa
    /// composição só existe renderizando-a de novo NAQUELE instante. Índices
    /// em `FrameSnapshot::nested` (~0u = a composição de agora, a de sempre).
    /// Um por alvo no escopo 2 (mesma ordem de `adjustTargets`), um nos outros.
    struct AdjustTime {
        u32 now = ~0u;                 ///< o instante mostrado no lugar do atual
        u32 next = ~0u;                ///< o quadro seguinte (mistura, optical flow)
        f32 blendT = 0.0f;             ///< peso do seguinte (0 = só `now`)
        u8  blendMode = 0;             ///< 1 mistura, 2 movimento (optical flow)
        f32 vectorBlur = 0.0f;         ///< Motion Blur por vetores: fração do par que o obturador cobre
        f32 flowBase = 0.0f;
        u8 flowQuality = 1;            ///< 0 rápida, 1 boa, 2 melhor, 3 neural (aqui: melhor)
        f32 flowBias = 0.5f;           ///< Fantasma (0) ↔ Deformação (1)
        FlowControls flowCtl{};        ///< 1.2.0: rastreio e quadro intermediário
        u32 channel[3] = {~0u, ~0u, ~0u};   ///< RGB no tempo (~0u = agora)
        bool rgb = false;
        u32 history = ~0u;             ///< o passado (Detectar movimento, Datamosh...)
        bool hasHistory = false;
        /// A composição de agora SEM a cor de fundo (efeitos que leem o alfa:
        /// sombra, borda, contorno, Solid Matte). Só no escopo 0.
        u32 bare = ~0u;
        std::vector<TemporalSample> echo;   ///< Eco: amostras (nested ~0u = agora)
        /// Aprimorar: a composição abaixo em t ± k (os vizinhos do efeito).
        std::vector<NeighborSample> neighbors;
        [[nodiscard]] bool active() const noexcept {
            return now != ~0u || rgb || hasHistory || bare != ~0u || !echo.empty() || vectorBlur != 0.0f
                || !neighbors.empty();
        }
    };
    std::vector<AdjustTime> adjustTime;
    /// Partículas (8.2): cena 3D, espaço mundo, histórico e desfoque por tempo.
    ParticleSpace particle;
};

struct CachedCompositionFrame {
    TextureHandle texture{};
    const u16* pixels = nullptr;
};

struct FrameSnapshot {
    Status effectFailure{};   ///< preparation failure belonging to this snapshot
    std::unique_ptr<Layer> temporalPrefixLayer;
    std::vector<std::unique_ptr<Layer>> precompControlLayers;
    u64 temporalSourceLayer = 0;
    bool temporalEligible = false, temporalModelSpace = false;
    cut_transition::Sample cutTransition{};
    u64 temporalComposition = 0, temporalRevision = 0, temporalContentKey = 0;
    CachedCompositionFrame cachedComposition{};
    struct VideoSourceWait {
        LayerId layer{};
        AssetId asset{};
        u64 decodeWork = 0;   ///< successful reads, including discarded preroll
        bool opening = false;
        bool missing = false;
        bool stale = false;
        bool failed = false;
    };
    struct SceneExposureBatch {
        u32 scene = 0;
        u32 samplesPerBatch = 0;
        u64 renderBytesPerSample = 0;
        u64 sharedGeometryBytes = 0;
    };
    VideoStreamInfo playbackStream{};
    VideoSource::Stats playbackDecode{};
    i64 playbackTargetUs = 0, playbackPtsUs = -1, playbackDurationUs = 0;
    u32 playbackPixelFormat = 0;

    u32  compWidth = 0;
    u32  compHeight = 0;
    Vec4 background{0, 0, 0, 1};   ///< linear
    FrameIndex time{0};
    std::vector<RenderLayer> layers;   ///< do fundo para a frente
    std::vector<EffectPlan>  plans;    ///< um por layer (mesmo índice)
    /// Grupos 3D do frame (layers 3D consecutivas da pilha). O RenderLayer do
    /// grupo aponta para cá.
    std::vector<scene3d::SceneFrame> scenes;
    /// Pure 3D exposures may retire geometry uploads between sample batches.
    /// All evaluated temporal samples remain immutable in `scenes`.
    std::vector<SceneExposureBatch> sceneExposureBatches;
    u32  videoLayers = 0;
    u32  staleVideoFrames = 0;         ///< mostrando frame aproximado (scrub)
    u32  missingVideoFrames = 0;       ///< nenhum frame ainda (primeiro decode)
    /// Export-only pending sources, including omitted layers and nested clips.
    /// Each source owns its watchdog; another decoder cannot renew its clock.
    std::vector<VideoSourceWait> videoSourceWaits;
    /// Camadas visíveis no instante que ficaram de fora por estarem inteiras
    /// fora da composição (sem decode, sem passe). Fase 8C §20.
    u32  culledLayers = 0;
    /// Pré-composições deste quadro (cada uma com o seu próprio snapshot,
    /// no tempo da fonte da camada). `target` = onde ela foi composta.
    std::vector<std::unique_ptr<FrameSnapshot>> nested;
    FGTexture target{};
    /// Glifos das camadas de texto deste quadro (a camada guarda o trecho).
    std::vector<GlyphInstance> glyphs;
    u32 glyphBase = 0;   ///< onde este snapshot começa no buffer do quadro (render)
    /// Blocos de máscara das camadas deste quadro (cabeçalhos + arestas).
    std::vector<Vec4> maskData;
    u32 maskBase = 0;    ///< onde este snapshot começa no buffer de máscaras (render)
    /// Malhas das camadas vetoriais (vec4) e onde começam no buffer do quadro.
    std::vector<Vec4> vec;
    u32 vecBase = 0;
    /// Histórico das partículas (8.2, render/ParticleScene.hpp) e onde começa.
    std::vector<Vec4> particleData;
    u32 particleBase = 0;
    void release_video_frames() noexcept {
        for (RenderLayer& layer : layers) {
            layer.source.frame.reset();
            layer.source.frameB.reset();
            layer.source.historyFrame.reset();
            for (auto& channel : layer.source.channel) channel.frame.reset();
            for (auto& sample : layer.temporal) sample.frame.reset();
            for (auto& sample : layer.neighbors) sample.frame.reset();
        }
        for (auto& child : nested) if (child) child->release_video_frames();
    }
};

/// 0.4.6: tipo da vista do editor (as vistas do After Effects).
enum class SceneViewKind : u8 {
    Orbit = 0,          ///< perspectiva livre (cena 3D, Vista personalizada 1..3)
    DefaultCamera = 1,  ///< câmera padrão da composição (ignora as camadas de câmera)
    Front, Back, Left, Right, Top, Bottom,   ///< sem perspectiva; `distance` = zoom (× altura)
};

struct SceneEditorView {
    bool enabled = false;
    f32 yaw = -30.0f, pitch = 20.0f, distance = 3.0f;
    SceneViewKind kind = SceneViewKind::Orbit;
    /// O ponto que a vista olha, somado ao centro da composição (a mãozinha da Cena 3D).
    f32 targetX = 0.0f, targetY = 0.0f, targetZ = 0.0f;
    /// Aurea PC (Cena 3D, Numpad 5): a órbita sem perspectiva. Falso = como sempre.
    bool orthographic = false;
};
[[nodiscard]] scene3d::SceneCamera scene_editor_camera(u32 width, u32 height, const SceneEditorView& view) noexcept;
[[nodiscard]] Mat4 scene_editor_projection(u32 width, u32 height, const SceneEditorView& view) noexcept;

enum class PreviewGridBlend : u32 { Normal, Difference, HighContrast };

/// O cabelo que a pessoa está mexendo (Engine::character_pad_move): some sozinho,
/// só na prévia. `control` = o Controle do rig dentro da composição `composition`.
struct LiveHair {
    static constexpr u32 kLinks = 4;
    u64 composition = 0, control = 0;
    Vec2 link[kLinks]{};
    f32 pull = 0.0f;
    bool on = false;
};

struct RenderSettings {
    /// 18/12/2026: época global das edições do motor para o cache dos efeitos por
    /// camada da prévia. 0 = cache desligado (export, testes, chamadas diretas).
    u64 layerFxCacheEpoch = 0;
    // Nonzero only for the editor's composed-frame cache. Final export ignores it.
    u64 previewCacheRevision = 0;
    u64 previewCacheComposition = 0;
    // Whole-project revision used for the shader scan, independent of composed-frame caching.
    // Zero keeps the conservative behavior for callers without a revision contract.
    u64 warmupRevision = 0;
    /// 18/12/2026 (vitals da 1.2.2: "Scudo ... Out of memory" em create_pipeline
    /// dentro do flush_warmup). Pré-aquecer compila os pipelines de TODOS os efeitos
    /// do projeto de uma vez, e o driver segura memória por pipeline. Aparelho de
    /// pouca memória: no máximo kLowMemoryPrewarmCap por projeto (o resto compila
    /// no primeiro uso). Aviso de memória do sistema: nada agora.
    bool prewarmLowMemory = false;
    bool prewarmHold = false;
    bool previewCacheOnly = false; // prepare a future frame without presenting it
    // Quadro de outra qualidade (refino parado, rascunho do dedo): passa ao lado da
    // prévia guardada. Trocar a chave por causa dele jogava fora tudo o que estava pronto.
    bool previewCacheBypass = false;
    bool rawPlayback = false;
    /// Prévia TOCANDO (o relógio do playback anda). Parado, no scrub, no preparo
    /// do buffer antes do play e no export: false. O TimeSlice em vídeo não
    /// tira o decoder do fluxo do playback para buscar faixas enquanto toca.
    bool previewPlaying = false;
    bool previewWarming = false;   ///< preparo dos primeiros quadros do play (mesma regra de quadros de quem toca)
    u64 previewPlaybackGeneration = 0; ///< discontinuities, including seeks and scrub
    /// Opt-in completed540p composition. Default leaves ordinary preview/export
    /// unchanged; presentation still applies the normal zoom/color/checkerboard.
    TextureHandle cachedComposition{};
    const u16* cachedCompositionPixels = nullptr; // one-frame upload, copied during begin_frame
    // Preview-only child composition lookup. A miss follows ordinary preparation.
    CachedCompositionFrame (*nestedCacheLookup)(void*, CompositionId, FrameIndex) = nullptr;
    void* nestedCacheContext = nullptr;
    u64 mediaGeneration = 0;
    LiveHair liveHair{};           ///< ignored by finalQuality/export
    SceneEditorView sceneEditor{}; ///< transient preview observer; ignored by finalQuality/export

    u32  previewNumerator = 1;
    u32  previewDenominator = 1;
    bool dither = true;
    bool gpuTimers = true;
    /// Cor atrás da composição na área de preview (linear). É o fundo da
    /// marca (#0F141A), para o preview não "piscar" contra a interface.
    Vec4 editorBackground{0.0048f, 0.0070f, 0.0103f, 1.0f};
    /// Área de trabalho em volta da composição (letterbox do preview), já
    /// CODIFICADA (o swapchain é UNORM e o passe de saída limpa com ela).
    /// #141416 (0.4.1, mockup "interface 03"; antes #262C35): clara o bastante para uma composição preta não se confundir
    /// com o entorno, escura o bastante para não brigar com o vídeo.
    Vec4 pasteboard{0.0784f, 0.0784f, 0.0863f, 1.0f};
    f32  viewportZoom = 1.0f;
    Vec2 viewportPan{0.0f, 0.0f};
    // Omega chrome (área 02): modos de visão da prévia (Engine::set_preview_view).
    // Valem só na composição da raiz e nunca com `finalQuality` (export).
    u8   viewSelection = 0;          ///< 0 normal, 1 só as escolhidas, 2 escolhidas a 50 %
    u32  viewSelectionCount = 0;
    u64  viewSelectionIds[64]{};     ///< ids empacotados (Engine::kOmegaViewMaxIds)
    bool pixelPreview = false;       ///< saída por vizinho mais próximo (pixels reais)
    /// AE layers (B10): guias desenhadas só na saída da tela (output.frag):
    /// bit 0 grade, bit 1 margens de ação/título, bit 2 réguas. 0 no export.
    u32  previewGuides = 0;
    f32  guideGridSpacing = 100.0f;  ///< px da composição entre as linhas da grade
    u32  guideGridRgb = 0xFFFFFF;   ///< RGB codificado da grade (0xRRGGBB)
    PreviewGridBlend guideGridBlend = PreviewGridBlend::Normal;
    /// Export: amostras de desfoque de movimento da qualidade final
    /// (`MotionBlurSettings::samples`); a prévia também, reduzida pela folga do aparelho.
    bool finalQuality = false;
    /// Export: a foto que saiu da RAM é lida do arquivo AQUI, em vez de o quadro
    /// sair incompleto e voltar quando ela chegar (o caminho da prévia).
    bool waitImages = false;
    /// Export (0.3.0, OfflineFrameRenderer): o prazo do quadro exato passou.
    /// Logo depois da entrada de um clipe o aproximado À FRENTE do alvo também
    /// vale (ainda só do mesmo trecho): sem isso o quadro preso logo depois de
    /// um corte não tinha candidato e o export parava ali.
    bool approximateAhead = false;
    /// Exact captures can finish pure, unblurred groups before their 2D graph.
    /// Their immutable scene state, shadow resolution and post quality stay exact.
    bool stageUnblurredScenes = false;
    /// Whole-graph OOM may recover with the same ordered passes. Offline
    /// callers wait bounded fences; display callers resume between render turns.
    bool allowGraphSegments = true;
    /// Incremental, opt-in offline path; authored samples and quality are kept.
    /// Mixed planes/particles and nested compositions retain the original path.
    bool boundedSceneExposure = false;
    u64 sceneExposureBatchBudgetBytes = 32ull << 20;
    const std::atomic<bool>* cancelFlag = nullptr;
    /// Vigia do export: cada passo do quadro marca a hora aqui.
    std::atomic<u64>* heartbeatNs = nullptr;
    void beat() const noexcept { if (heartbeatNs) heartbeatNs->store(monotonic_ns(), std::memory_order_release); }
    u64 sceneExposureFenceTimeoutNs = 120ull * 1000 * 1000 * 1000;
    /// Capture recovery shares the caller's absolute clock, including the
    /// failed whole compile. Only a completed submitted fence may renew its
    /// no-progress window; export and ordinary preview leave these null.
    u64 (*offscreenFenceDeadline)(void*) = nullptr;
    void (*offscreenFenceSubmitted)(void*, u64) = nullptr;
    void (*offscreenFenceCompleted)(void*, u64) = nullptr;
    void* offscreenFenceContext = nullptr;
    /// Exact offscreen captures enqueue cold local AI, then wait without holding
    /// the renderer lock. Export's private renderer keeps synchronous inference.
    bool deferLocalAi = false;
    /// Preview sob calor (ThermalManager): fração do custo das operações
    /// caras — resolução do optical flow, partículas, amostras de desfoque.
    /// 1 = completo; ≤ 0,25 também troca o movimento de pixels pela mistura.
    /// O export sempre usa 1.
    f32  heavyScale = 1.0f;
    /// Piso do APARELHO (calor/tier) só, sem o AUTO. O Smooth Motion do preview
    /// cai para a mistura por ele: com o AUTO no piso, o fluxo ligava/desligava
    /// a cada medição (beta 08/10, "Smooth Motion não funciona direito").
    f32  flowPolicyScale = 1.0f;
    /// Botões do preview AUTO 2.0 (Fase 8C): cada sistema lê o seu pelo
    /// `Renderer::preview_quality()`. O efetivo é o menor entre isto e
    /// `heavyScale`; com `finalQuality` tudo volta a 1 (o export não muda).
    PreviewQuality quality{};
    /// Sistemas pesados (8E) botão a botão. Com `heavyExplicit` falso sai de
    /// `HeavyQuality::from_scale(heavyScale, previewDenominator)`; o export
    /// (finalQuality) ignora os dois e usa `HeavyQuality::full()`.
    HeavyQuality heavy{};
    bool heavyExplicit = false;
};

/// A qualidade dos sistemas pesados que vale para estes ajustes (export = cheia).
[[nodiscard]] HeavyQuality resolve_heavy(const RenderSettings& s) noexcept;

/// Alvo fora da tela (export, testes visuais): a composição é escrita nesta
/// textura (RGBA16F, tamanho da composição × escala).
struct OffscreenTarget {
    TextureHandle texture{};
    u32 width = 0;
    u32 height = 0;

    /// Export: se válidos, a composição também sai em Y'CbCr 4:2:0 8 bits
    /// BT.709 de faixa limitada — Y em R8 (largura × altura) e CbCr em RG8
    /// (metade de cada lado). É o NV12 que o encoder recebe.
    TextureHandle yPlane{};
    TextureHandle uvPlane{};
    bool encodeDither = true;
    /// Planos em RGBA8 de 1/4 da largura (4 bytes por fragmento, os MESMOS
    /// bytes do R8/RG8): yuv_encode_packed.frag. Exige largura múltipla de 4.
    bool packedYuv = false;
    /// Export sobreposto: se válidos, os planos Y e CbCr são copiados para
    /// estes buffers de leitura NO MESMO frame (sem submissão extra nem espera);
    /// quem chama espera o fence do frame e lê do buffer mapeado.
    BufferHandle yReadback{};
    BufferHandle uvReadback{};
    /// Spatial detail enhancement on the full-resolution composition.
    bool enhanceDetail = false;
    /// surface-direct (Android): se válido, a composição também sai em
    /// R'G'B' de 8 bits neste alvo RGBA8 (memória de AHardwareBuffer), do
    /// mesmo tamanho dos planos NV12, que continuam sendo gerados.
    TextureHandle rgb{};
    /// surface-direct confirmado (1o pacote conferido): pula os passes NV12 e
    /// o readback; só o `rgb` é escrito.
    bool rgbOnly = false;

    /// Teste do passe de SAÍDA sem swapchain: quando válido, a composição
    /// (`texture`) ainda é composta, e depois vai para este alvo UNORM pelo
    /// MESMO passe "saida" do preview — letterbox, zoom, pan, pré-rotação e a
    /// média de área do encolhimento — como se ele fosse a imagem do
    /// swapchain com `displayRotation`. É o que o host consegue exercer do
    /// caminho do aparelho (que só existe com superfície). Sem planos NV12.
    TextureHandle display{};
    u32 displayWidth = 0;
    u32 displayHeight = 0;
    SurfaceRotation displayRotation = SurfaceRotation::None;
};

/// Custo medido de um frame, por etapa. GPU vem das timestamp queries (de um
/// frame já concluído); 0 = não medido, nunca "instantâneo".
struct RenderTimings {
    f32 videoUploadMs = 0.0f;
    f32 cpuPrepareMs = 0.0f;
    f32 cpuRecordMs = 0.0f;
    f32 sceneExposureRecordMs = 0.0f;
    f32 sceneExposureWaitMs = 0.0f;
    u32 sceneExposureBatches = 0;
    f32 acquireWaitMs = 0.0f;   ///< espera por imagem do swapchain / fence
    f32 presentMs = 0.0f;
    f32 gpuTotalMs = 0.0f;
    f32 gpuColorConvMs = 0.0f;
    f32 gpuEffectsMs = 0.0f;
    f32 gpuBlurMs = 0.0f;
    f32 gpuGlowMs = 0.0f;
    f32 gpuCompositeMs = 0.0f;
    f32 gpuOutputMs = 0.0f;
    bool gpuMeasured = false;
    /// Latest-submission queries cannot represent a memory-segmented frame.
    bool gpuProfileFragmented = false;
};

class Renderer final : public EffectResources {
public:
    Renderer();
    ~Renderer() override;

    Renderer(const Renderer&) = delete;
    Renderer& operator=(const Renderer&) = delete;

    // Omega exportação (bug 12): a varredura dos caches por quadro (espectros,
    // profundidade, TimeSlice, fluxo, LUTs, cópias lineares) roda a cada 120
    // quadros do BACKEND desde a última — não quando o número é múltiplo de 120,
    // que um contador que pula de k em k (motion blur 3D em lotes) nunca acerta.
    // Contador que voltou (GPU recriada) varre de novo.
    [[nodiscard]] static constexpr bool resource_sweep_due(u64 frameNumber, u64 lastSweep) noexcept {
        return frameNumber < lastSweep || frameNumber - lastSweep >= 120;
    }

    /// Cria shaders, samplers e PRÉ-AQUECE todos os pipelines embutidos.
    [[nodiscard]] Status initialize(GPUBackend& backend, const EffectRegistry& effects) noexcept;
    void shutdown() noexcept;
    /// Offline export only: caller proved every submission/upload completed
    /// and excludes new work referencing this renderer through retirement.
    void shutdown_after_gpu_done() noexcept;
    /// O dispositivo morreu: esquece todos os objetos de GPU sem destruí-los.
    void forget_device() noexcept;
    [[nodiscard]] bool ready() const noexcept { return backend_ != nullptr; }

    /// Fase 1 (sob o lock do modelo).
    void prepare(const Composition& comp, const Project& project, FrameIndex time,
                 MediaManager* media, const ImagePixels* (*imageLookup)(void*, AssetId), void* imageCtx,
                 const RenderSettings& settings, u64 frameNumber, i32 playDirection,
                 DecodeMode decodeMode, f32 speed, FrameSnapshot& out,
                 f64 exactTime = std::numeric_limits<f64>::quiet_NaN(),
                 LayerId prefixLayer = {}, u32 prefixEnd = kInvalidIndex,
                 const CompositionRef* instance = nullptr);

    void prepare_raw(LayerId id, const Layer& layer, const Asset& asset, i64 mediaUs,
                     MediaManager& media, u64 frameNumber, DecodeMode mode,
                     i32 direction, f32 speed, u64 epoch, FrameSnapshot& out);

    /// Poll final CPU environment jobs without waiting on their futures.
    /// Busy means preparation is still pending; the caller owns one fixed
    /// resource deadline and preserves snapshot/project ownership between polls.
    /// Ready maps upload into the ordinary GPU caches, without extra CPU copies.
    [[nodiscard]] Status prepare_capture_resources(FrameSnapshot& snapshot,
                                                   const RenderSettings& settings) noexcept;

    /// Fase 2 (sem lock). `offscreen` nulo = apresenta no swapchain.
    [[nodiscard]] Status render(FrameSnapshot& snapshot, const RenderSettings& settings,
                                const OffscreenTarget* offscreen, FrameStats& stats,
                                RenderTimings& timings) noexcept;
    [[nodiscard]] bool preview_graph_pending() const noexcept { return previewGraph_.active; }
    /// Returns Busy while genuine GPU work is pending, without waiting for it.
    /// The caller must preserve the prepared snapshot until completion/cancel.
    [[nodiscard]] Status continue_preview_graph(FrameStats&, RenderTimings&) noexcept;
    void cancel_preview_graph() noexcept;
    [[nodiscard]] bool preview_graph_settings_match(const RenderSettings&) const noexcept;

    /// Automatic capture phases are bounded to four pure groups, each at most
    /// 320 x 320. Explicit RenderSettings retain their independent full-quality
    /// multi-scene path; larger automatic captures use ordinary composition.
    [[nodiscard]] static bool can_stage_small_scene_capture(const FrameSnapshot& snapshot,
                                                            u32 width, u32 height) noexcept;
    /// After a partial graph allocation failure, wait for its submitted uploads
    /// before discarding only unleased transient targets. A timeout keeps the
    /// pending frame and blocks the next graph from acquiring those targets.
    [[nodiscard]] Status reclaim_failed_transients(u64 timeoutNs = 0) noexcept;
    [[nodiscard]] static bool has_unblurred_scene_targets(const FrameSnapshot& snapshot) noexcept;

    /// Descarta texturas de imagem e LUTs (projeto fechado).
    void release_project_resources() noexcept;

    void set_preview_cache_budget(u64 bytes) noexcept;
    [[nodiscard]] u64 preview_cache_budget() const noexcept { return previewCacheBudget_; }
    /// Pressão de memória (trim RUNNING_LOW+): solta todos os quadros guardados
    /// da prévia; devolve quantos tinham textura. Com o lock de render.
    u32 release_preview_cache() noexcept;
    /// Classe de memória LOW (Engine::low_memory_device): sombra do PREVIEW até
    /// 2048 e cache do Roto Brush pela metade. O export não muda.
    void set_low_memory_device(bool low) noexcept;
    [[nodiscard]] bool low_memory_device() const noexcept { return lowMemoryDevice_; }
    /// 1.0.7.1: último recurso do export antes de falhar por memória — a cena
    /// 3D passa a sombra de 4096 para 2048 e o MSAA para no máximo 2×. Uma vez
    /// por Renderer (o do export é próprio da sessão); false = já reduzido.
    [[nodiscard]] bool reduce_export_scene_memory() noexcept {
        if (exportSceneMemoryReduced_) return false;
        exportSceneMemoryReduced_ = true;
        return true;
    }
    [[nodiscard]] bool export_scene_memory_reduced() const noexcept { return exportSceneMemoryReduced_; }
    /// 1.1.4: amostras e passo do motion blur dos grupos 3D na qualidade final
    /// (ShutterPlan.hpp, kMobileSceneExposureSampling). Sem chamada, o padrão
    /// da plataforma: Android/iOS 32 amostras e 1 px; PC como antes.
    void set_export_scene_sampling(SceneExposureSampling sampling) noexcept {
        exportSceneSampling_ = sampling; exportSceneSamplingSet_ = true;
    }
    [[nodiscard]] SceneExposureSampling export_scene_sampling() const noexcept;
    /// 1.1.4: teto de amostras por grupo 3D de uma NOVA tentativa de export
    /// depois de estouro de GPU/memória (ExportAttempts.hpp,
    /// export_retry_reduction); 0 = nenhum. Quando corta, avisa
    /// (kReducedMotionBlur).
    void set_export_retry_blur_cap(u32 cap) noexcept { exportRetryBlurCap_ = cap; }
    [[nodiscard]] u32 export_retry_blur_cap() const noexcept { return exportRetryBlurCap_; }
    /// 1.1.4: teto de amostras 3D por envio aprendido no export (um lote que
    /// passou de kSlowSceneExposureBatchNs reduz os próximos à metade); 0 = sem.
    [[nodiscard]] u32 scene_exposure_batch_cap() const noexcept { return sceneExposureBatchCap_; }
    /// Edição local: descarta só os quadros guardados em [start, end).
    void invalidate_preview_frames(i64 start, i64 end) noexcept;
    void clear_preview_cache() noexcept;
    [[nodiscard]] u32 configure_preview_cache(u32 width, u32 height, const RenderSettings& settings) noexcept;
    [[nodiscard]] bool preview_cached(FrameIndex time) const noexcept;
    [[nodiscard]] u32 preview_cached_count() const noexcept;
    [[nodiscard]] bool last_preview_cache_hit() const noexcept { return previewCacheHit_; }
    /// Thread-safe UI snapshot; no render lock, GPU wait or cache-vector access.
    /// Writes at most 30 absolute [start, end) frame pairs and returns pairs written.
    [[nodiscard]] u32 copy_preview_buffer_ranges(u64 revision, u64 composition,
                                                 i64* outPairs, u32 capacityRanges) const noexcept;

    /// Pressão de memória do sistema (Fase 8 §13), com o lock de render do
    /// motor. `stage` segue aurea::TrimStage: ≥ 4 solta o cache de render que
    /// não entrou no último quadro (`frameNumber`) — planos de vídeo, flow,
    /// máscara, LUT, malha vetorial e o pool transitório; ≥ 6 solta os
    /// assets 3D sem uso. O quadro na tela não perde nada. Devolve quantas
    /// texturas saíram.
    u32 trim_memory(u8 stage, u64 frameNumber) noexcept;

    /// A PRÉVIA DE UM EFEITO (Fase 7.3 §13–§15): o efeito de verdade, com os
    /// valores PADRÃO da declaração, rodando sobre a cartela de demonstração
    /// (`effects/preview_plate.frag`). Um frame, fora da tela, sem projeto e
    /// sem composição — a prévia de um efeito não depende do que está aberto.
    ///
    /// Sai RGBA8 sRGB de alfa reto, do tamanho pedido. Devolve `NotImplemented`
    /// para efeito que não faz sentido num quadro solto (temporal, global) e
    /// `PipelineCompileFailed` quando o efeito não conseguiu montar os passes —
    /// nos dois casos a UI mostra a cartela genérica.
    /// Foto de base das prévias de efeito (RGBA8 sRGB, alfa reto). Vazia =
    /// a cartela de teste gerada no shader.
    void set_effect_preview_source(std::vector<u8> rgba, u32 width, u32 height) noexcept;
    /// Rig 2D em MONTAGEM: esta camada (id sem sal) aparece sem deformação no
    /// preview, para as juntas baterem com o desenho. 0 = nenhuma. O export
    /// (finalQuality) ignora.
    void set_rig_setup_layer(u64 layerId) noexcept { rigSetupLayer_.store(layerId, std::memory_order_relaxed); }
    [[nodiscard]] Status render_effect_preview(const EffectRegistry& effects, EffectTypeId type,
                                               u32 width, u32 height, std::vector<u8>& outRgba,
                                               bool comparison = false, bool pluginAdmission = false) noexcept;
    /// A MINIATURA do catálogo (1.1.5): o quadro inteiro com o efeito, opaco, no
    /// instante da prévia. Efeito de tempo, com histórico ou global também tem
    /// imagem: sai da sequência, sobre a foto em movimento.
    /// A cena e os valores próprios do efeito na imagem do catálogo (EffectThumbnails.hpp).
    void tune_effect_preview_sequence(const EffectRegistry& effects, EffectPreviewSequence& seq) noexcept;
    [[nodiscard]] Status render_effect_thumbnail(const EffectRegistry& effects, EffectTypeId type, u32 width,
                                                 u32 height, std::vector<u8>& outRgba) noexcept;
    /// O efeito com os valores de um PRESET sobre uma imagem da CPU (RGBA8 sRGB
    /// de alfa reto, `width`×`height`): as miniaturas dos looks (Filtros).
    [[nodiscard]] Status render_effect_preset_preview(const EffectRegistry& effects, EffectTypeId type, u32 width,
                                                      u32 height, const u8* sourceRgba, const EffectPreset* preset,
                                                      std::vector<u8>& outRgba) noexcept;

    /// PRÉVIA ANIMADA (ver EffectPreviewScene). `prepare` captura as fontes
    /// (a foto/cartela com folga, uma vez); cada `frame` renderiza UM quadro
    /// antes/depois (RGBA8 sRGB de alfa reto, `width`×`height`). Separados para
    /// o motor soltar o mutex de render entre quadros (o preview do editor não
    /// espera a sequência inteira). Efeito de tempo e global entram aqui: o
    /// resultado temporal é montado sobre a cena que anda.
    [[nodiscard]] Status prepare_effect_preview_sequence(const EffectRegistry& effects, EffectTypeId type,
                                                         u32 width, u32 height, u32 frames,
                                                         EffectPreviewScene scene, EffectPreviewSequence& out) noexcept;
    [[nodiscard]] Status render_effect_preview_sequence_frame(const EffectRegistry& effects,
                                                              const EffectPreviewSequence& sequence, u32 index,
                                                              std::vector<u8>& outRgba) noexcept;
    /// Tudo de uma vez (testes): `frames` quadros concatenados em `outRgba`.
    [[nodiscard]] Status render_effect_preview_sequence(const EffectRegistry& effects, EffectTypeId type,
                                                        u32 width, u32 height, u32 frames, EffectPreviewScene scene,
                                                        std::vector<u8>& outRgba,
                                                        EffectPreviewSequenceInfo* info = nullptr) noexcept;

    /// De onde vêm os modelos 3D (o motor guarda os SceneAsset).
    using ModelLookup = std::shared_ptr<const scene3d::SceneAsset> (*)(void* ctx, AssetId id);
    /// O último quadro deixou alguma camada de fora por recurso pendente? (lê e zera)
    [[nodiscard]] bool take_incomplete() noexcept {
        const bool b = incomplete_; incomplete_ = false; incompleteMarks_ = pairWaitMarks_ = 0; return b;
    }
    /// 0.5.2 (E1): algum quadro desde a última leitura saiu SEM um recurso que
    /// nunca vai chegar nesta sessão (o modelo 3D que falhou ao subir). Ao
    /// contrário de take_incomplete, o quadro está pronto: é o que a prévia
    /// mostra (sem aquilo), e o export o codifica e avisa em vez de esperar
    /// para sempre. Lê e zera; o ponto (arquivo:linha) fica nos getters.
    [[nodiscard]] bool take_unavailable() noexcept { const bool b = unavailable_; unavailable_ = false; return b; }
    [[nodiscard]] const char* unavailable_file() const noexcept { return unavailableFile_; }
    [[nodiscard]] u32 unavailable_line() const noexcept { return unavailableLine_; }
    /// 0.5.2 (E1): o quadro ficou incompleto por FALTA DE MEMÓRIA (buffer de
    /// glifos, vetores ou máscaras não alocado). Não é "nunca chega": um degrau
    /// com menos pixels pode resolver, e um texto sumir do vídeo é pior que a
    /// falha — o export não aceita o quadro sem ele. Lê e zera.
    [[nodiscard]] bool take_memory_short() noexcept { const bool b = memoryShort_; memoryShort_ = false; return b; }
    /// Onde o último quadro incompleto foi marcado (arquivo:linha do motor), para
    /// o motivo do export dizer QUAL recurso faltou. Nulo = nenhum ainda.
    /// 0.3.2: o que a qualidade final teve de reduzir nos quadros desde a
    /// última leitura (bits de RenderReduction). O export avisa a pessoa em vez
    /// de só registrar no log.
    enum RenderReduction : u32 {
        kReducedMotionBlur = 1u << 0,   ///< menos amostras de motion blur que o pedido (ou nenhuma) em algum grupo
    };
    [[nodiscard]] u32 take_reductions() noexcept { const u32 r = reductions_; reductions_ = 0; return r; }
    [[nodiscard]] const char* incomplete_file() const noexcept { return incompleteFile_; }
    [[nodiscard]] u32 incomplete_line() const noexcept { return incompleteLine_; }
    [[nodiscard]] u32 local_ai_pending() const noexcept { return localAiPending_; }
    void set_model_lookup(ModelLookup fn, void* ctx) noexcept { modelLookup_ = fn; modelCtx_ = ctx; }
    using HdriLookup = std::shared_ptr<const scene3d::HdriPixels> (*)(void* ctx, AssetId id);
    using CubeLookup = std::shared_ptr<const CubeLut> (*)(void* ctx, AssetId id);
    void set_cube_lookup(CubeLookup fn, void* ctx) noexcept { cubeLookup_ = fn; cubeCtx_ = ctx; }
    void set_hdri_lookup(HdriLookup fn, void* ctx) noexcept { hdriLookup_ = fn; hdriCtx_ = ctx; }
    /// Resolve o ambiente PRÓPRIO de uma camada 3D para a instância (v22):
    /// sem `Custom`, a instância fica com o ambiente do grupo. `layerTime` =
    /// tempo local da camada (quadros, fracionário): as trilhas
    /// TrackProperty::ObjectLight (luz e reflexo, giro, exposição e altura com
    /// keyframe) são lidas nele.
    void fill_object_environment(const Layer& l, scene3d::SceneInstance& inst, f64 layerTime = 0.0) noexcept;
    [[nodiscard]] const scene3d::SceneStats& scene_stats() const noexcept { return scene3d_.stats(); }
    [[nodiscard]] bool environment_pending() const noexcept { return scene3d_.environment_pending(); }
    /// Uploads (modelo, textura, imagem) ainda na fila: progresso de GPU para o export.
    [[nodiscard]] usize pending_uploads() const noexcept { return uploads_.size(); }
    /// 1.1.4: modelo 3D esperando a nova tentativa de upload depois de falta
    /// de memória (SceneRenderer::model): ainda chega, o quadro só espera.
    [[nodiscard]] bool scene_model_retry_pending() const noexcept { return scene3d_.model_retry_pending(); }
    [[nodiscard]] bool simulation_pending() const noexcept { return simulationPending_; }
    [[nodiscard]] u64 simulation_progress() const noexcept;
    [[nodiscard]] scene3d::SceneRenderer& scene_renderer() noexcept { return scene3d_; }
    [[nodiscard]] u64 scene_resident_bytes() const noexcept { return scene3d_.resident_bytes(); }
    [[nodiscard]] u64 static_pose_cache_bytes() const noexcept { return staticPoseBytes_; }
    /// Contadores dos sistemas pesados (texto, vetor, máscara, flow, partículas, 3D).
    [[nodiscard]] const HeavyStats& heavy_stats() const noexcept { return heavyStats_; }
    void reset_heavy_stats() noexcept { heavyStats_ = HeavyStats{}; }
    /// A qualidade dos sistemas pesados do último quadro renderizado.
    [[nodiscard]] const HeavyQuality& heavy_quality() const noexcept { return heavyQ_; }
    /// Benchmark A/B do instancing 3D (padrão: ligado).
    void set_scene_instancing(bool on) noexcept { scene3d_.set_instancing(on); }
    /// Orçamento do cache do optical flow (padrão 48 MB; o gerenciador de
    /// memória pode baixar sob pressão). Acima dele sai a camada mais antiga.
    void set_flow_cache_budget(u64 bytes) noexcept { flowCacheBudget_ = bytes; }
    /// 0.5.3: teto das faixas guardadas do TimeSlice (padrão 384 MB). O export
    /// passa uma parte do orçamento dele; os instantes de um quadro que não
    /// cabem perdem densidade em vez de esgotar a GPU (mínimo 16 MB).
    /// Cache dos efeitos por camada da prévia (0 = desligado).
    void set_layer_fx_cache_budget(u64 bytes) noexcept { layerFxCacheBudget_ = bytes; }
    [[nodiscard]] u64 layer_fx_cache_bytes() const noexcept { return layerFxCacheBytes_; }
    void layer_fx_cache_stats(u32& hits, u32& stores) const noexcept { hits = layerFxCacheHits_; stores = layerFxCacheStores_; }
    void set_slice_cache_budget(u64 bytes) noexcept { sliceCacheBudget_ = bytes > (16ull << 20) ? bytes : (16ull << 20); }
    [[nodiscard]] u64 slice_cache_budget() const noexcept { return sliceCacheBudget_; }
    void set_transient_cache_budget(u64 bytes) noexcept { pool_.set_budget(bytes); }
    /// 1.1.4: memória de CPU do quadro para as amostras de motion blur (texto,
    /// 3D, pré-composições). A prévia fica em 32 MiB; o export sobe conforme o
    /// orçamento do aparelho (1000 modelos 3D × 32 amostras pedem ~38 MiB).
    void set_exposure_state_budget(u64 bytes) noexcept {
        exposureStateBudget_ = std::max<u64>(bytes, 32ull << 20);
    }
    void set_transient_allocation_limit(u64 bytes) noexcept { pool_.set_allocation_limit(bytes); }
    void set_live_headroom(TransientTexturePool::LiveHeadroom headroom, void* context) noexcept {
        pool_.set_live_headroom(headroom, context);
    }
    void set_headroom_floor(TransientTexturePool::LiveHeadroom measure, void* context, u64 floorBytes) noexcept {
        pool_.set_headroom_floor(measure, context, floorBytes);
    }
    void set_tracked_resource_budget(u64 bytes, TransientTexturePool::KnownResourceUse knownUse = nullptr, void* context = nullptr) noexcept {
        pool_.set_tracked_resource_budget(bytes, knownUse, context);
        temporalBudget_ = bytes ? std::min<u64>(bytes / 8, 64ull << 20) : 32ull << 20;
    }
    [[nodiscard]] f32 effect_quality() const noexcept override { return heavyQ_.effects; }
    [[nodiscard]] f32 motion_analysis_scale() const noexcept override { return heavyQ_.flow; }
    [[nodiscard]] bool playback_frame() const noexcept override { return planPlayback_ && !heavyQ_.exportFrame; }

    // --- EffectResources -----------------------------------------------------
    bool motion_state(const Layer*, u64, f64, bool, EffectMotionState&) noexcept override;
    [[nodiscard]] bool host_world_2d(const Layer* host, f64 compTime, Mat4& out) noexcept override;
    void temporal_failure(Status failure) noexcept override;
    void effect_failure(Status failure) noexcept override;
    [[nodiscard]] TextureHandle curve_lut(const CurveData& curve) noexcept override;
    [[nodiscard]] TextureHandle cube_lut(AssetId id) noexcept override;
    [[nodiscard]] TextureHandle data_texture(u64 key, const Vec4* texels, u32 width, u32 height) noexcept override;
    [[nodiscard]] TextureHandle upload_effect_data(u64 key, const Vec4* texels, u32 width, u32 height) noexcept override;
    /// 0.4.6: imagens dos plugins ("textures"), RGBA8 por conteúdo (`key`).
    [[nodiscard]] TextureHandle image_texture(u64 key, const u8* rgba, u32 width, u32 height, bool srgb) noexcept override;
    /// Espectro do som de uma camada no instante do `prepare` em curso (ver
    /// EffectResources). Decodifica o trecho na hora (síncrono, cache de
    /// blocos próprio) e guarda a textura por (asset, amostra, faixas).
    [[nodiscard]] TextureHandle audio_spectrum(const AudioSpectrumRequest& request) noexcept override;
    [[nodiscard]] std::vector<Vec4> repeat_path(const Layer* host, u32 count, f32 phase, u64 guide = 0) noexcept override;
    [[nodiscard]] bool layer_world(const Layer* host, u64 ref, f64 compTime, LayerWorldInfo& out) noexcept override;
    [[nodiscard]] u32 layer_effect_values(const Layer* host, u64 ref, u32 type, f64 compTime, ParamValue* out,
                                          u32 capacity) noexcept override;
    [[nodiscard]] bool live_hair(u64 ref, Vec2* links, u32 count, f32& pull) noexcept override;
    /// Mapa de profundidade da fonte da camada no instante do `prepare` em
    /// curso (render/RendererDepth.cpp). Imagem: síncrono, uma vez. Vídeo: o
    /// export espera o quadro; o preview agenda e mostra o último pronto.
    [[nodiscard]] DepthMapResult depth_map(const DepthMapRequest& request) noexcept override;
    [[nodiscard]] u32 cutout_view(const Layer* layer, const EffectInstance* effect) const noexcept override;
    void set_cutout_view(const Composition* comp, const Layer* layer, const EffectInstance* effect,
                         const Asset* asset, u32 mode) noexcept;
    /// Forma de onda / Espectro de áudio (render/RendererAudio.cpp): o som da
    /// camada escolhida, com os efeitos de áudio dela, numa janela em volta do
    /// quadro. Preview: blocos que faltam são pedidos e o quadro volta
    /// (incompleto); export: decodifica na hora.
    [[nodiscard]] f64 frames_since_beat(f64 compositionTime) const noexcept override;
    [[nodiscard]] AudioAnalysisResult audio_analysis(const AudioAnalysisRequest& request) noexcept override;
    /// O cache de blocos do mixer (os mesmos blocos que tocam) e o resolvedor
    /// de caminhos do motor. Sem ele (testes), um cache próprio.
    void set_audio_source(audio::AudioBlockCache* shared, std::string (*resolve)(void*, const std::string&),
                          void* ctx) noexcept {
        sharedAudio_ = shared;
        audioResolve_ = resolve;
        audioResolveCtx_ = ctx;
    }
    /// O serviço dos mapas (testes e HUD); nulo até o primeiro pedido.
    [[nodiscard]] ai::DepthMapService* depth_service() noexcept { return depth_.get(); }
    [[nodiscard]] ai::DepthMapService* foreground_service() noexcept { return foreground_.get(); }
    /// Acquire under the render mutex. The caller can then await a cached result off the render thread.
    [[nodiscard]] std::shared_ptr<ai::DepthMapService> depth_analysis_service();
    [[nodiscard]] std::shared_ptr<ai::DepthMapService> foreground_analysis_service();
    [[nodiscard]] static u64 depth_source_key(u64 assetId, const Asset& asset) noexcept;
    [[nodiscard]] static u64 foreground_source_key(u64 assetId, const Asset& asset) noexcept;
    [[nodiscard]] static u64 foreground_image_key(u64 sourceKey, u32 width, u32 height) noexcept;
    [[nodiscard]] static u64 foreground_video_key(u64 sourceKey, i64 index) noexcept;
    /// Roto Brush (traços + propagação, RendererRoto.cpp); nulo até o primeiro pedido.
    [[nodiscard]] ai::RotoService* roto_service() noexcept { return roto_.get(); }
    /// Recorte do Rotobrush JÁ calculado da camada (CPU, RotoService::kSize²,
    /// 0..1) no quadro `frame` da fonte; nulo = ainda não há (o Fantoche usa
    /// como contorno da malha).
    [[nodiscard]] std::shared_ptr<const std::vector<f32>> roto_cached_matte(const Composition* comp, const Layer& layer,
                                                                            const EffectInstance& instance, i64 frame, const Asset* asset) noexcept;
    /// Remover fundo (render/RendererBgRemove.cpp). O cache dos recortes é
    /// compartilhado com o renderizador do export e salvo com o projeto (o
    /// motor o entrega aqui); sem ele, um cache próprio.
    void set_bg_matte_store(std::shared_ptr<ai::BgMatteStore> store) noexcept;
    /// "Recuperar" de um projeto que derrubou o app ao abrir: a prévia não desenha
    /// camadas 3D nem com efeito ligado. O projeto não muda; o export não usa isto.
    void set_light_open(bool on) noexcept { lightOpen_ = on; }
    [[nodiscard]] bool light_open() const noexcept { return lightOpen_; }
    [[nodiscard]] ai::BgRemoveService* bg_service() noexcept { return bg_.get(); }
    /// "Analisar clipe": os quadros da fonte que a camada usa, no worker.
    bool bg_analyze(const Project& project, const Composition& comp, const Layer& layer,
                    const EffectInstance& instance, MediaManager* media) noexcept;
    void bg_cancel_analysis(const Project& project, const Layer& layer, const EffectInstance& instance) noexcept;
    /// Estado do Remover fundo desta camada + instância: out[0] analisados,
    /// [1] total da análise, [2] analisando (0/1), [3] falhou (0 ou o motivo,
    /// DepthMapService::Failure), [4] recorte do quadro `sourceFrame` pronto,
    /// [5] quadros do clipe prontos, [6] quadros do clipe, [7] modelo efetivo
    /// (0 automático, 1 pessoa nativo). Falso = não é um Remover fundo.
    bool bg_status(const Project& project, const Composition& comp, const Layer& layer,
                   const EffectInstance& instance, i64 sourceFrame, i64* out8) noexcept;
    /// As chaves de recorte que valem para o projeto (o arquivo guarda só estas).
    static void bg_project_keys(const Project& project, std::vector<u64>& out);
    /// "Propagar clipe": todos os quadros da fonte da camada no worker do Roto.
    bool roto_propagate(const Project& project, const Composition& comp, const Layer& layer,
                        const EffectInstance& instance, MediaManager* media, bool refresh = false, bool freeze = false) noexcept;
    /// Estado do Roto DESTA trilha (camada + instância), para a UI:
    /// out[0] quadros propagados, [1] total da propagação, [2] propagando (0/1),
    /// [3] falhou (0 = não; senão o motivo, DepthMapService::Failure: 1 geral,
    /// 2 rede, 3 leitura do vídeo, 4 memória), [4] recorte do quadro `sourceFrame` pronto (0/1),
    /// [5] quadros do clipe já com recorte válido, [6] quadros do clipe,
    /// [7] há traços (0/1). Falso = camada sem Rotobrush com traços.
    bool roto_status(const Project& project, const Composition& comp, const Layer& layer,
                     const EffectInstance& instance, i64 sourceFrame, i64* out8, u32* strokeCounts) noexcept;
    void set_foreground_model_directory(std::string path);

    // --- Consultas -------------------------------------------------------------
    [[nodiscard]] const FrameGraph::Stats& graph_stats() const noexcept { return graph_.stats(); }
    [[nodiscard]] const FrameGraph& frame_graph() const noexcept { return graph_; }
    [[nodiscard]] const TransientTexturePool::Stats& pool_stats() const noexcept { return pool_.stats(); }
    /// Tempos de GPU por passe lidos no último `render` com `gpuTimers`
    /// (rótulos estáticos; os de um quadro já concluído pela GPU).
    [[nodiscard]] u32 last_gpu_passes(const GpuTiming*& out) const noexcept { out = timingScratch_.data(); return lastGpuPasses_; }
    [[nodiscard]] ShaderLibrary& shaders() noexcept { return shaders_; }
    [[nodiscard]] u32 pipelines_prewarmed() const noexcept { return prewarmed_; }
    /// 0.5.2 (E4): antes de initialize. Falso = o renderizador do export: a
    /// abertura compila só o pipeline de composição (o resto no primeiro uso,
    /// dentro do quadro, com o vigia do render e o cancelar do export) e não
    /// exige o de saída para a tela, que ele nunca usa. A partida no PowerVR
    /// GE8320 recompilava a lista base inteira sob o renderMutex_, sem cancelar.
    void set_startup_prewarm(bool enabled) noexcept { startupPrewarm_ = enabled; }
    /// Pipelines de efeito/3D compilados pela varredura do projeto (fora do
    /// playback), depois da abertura. Teste de abertura e HUD.
    [[nodiscard]] u32 pipelines_warmed_for_project() const noexcept { return warmedForProject_; }
    [[nodiscard]] bool last_frame_zero_copy() const noexcept { return lastZeroCopy_; }
    [[nodiscard]] u64 video_plane_upload_bytes() const noexcept { return videoPlaneUploadBytes_; }
    [[nodiscard]] std::string graph_dump() const { return graph_.dump(); }
    [[nodiscard]] u32 frames_rendered() const noexcept { return framesRendered_; }
    /// Reduções do preview em vigor no quadro sendo preparado/renderizado
    /// (tudo 1 no export). Os sistemas pesados (3D, partículas, flow, blur)
    /// leem daqui o botão deles.
    [[nodiscard]] const PreviewQuality& preview_quality() const noexcept { return quality_; }
    /// O efetivo de um `RenderSettings` (a mesma regra do prepare/render).
    [[nodiscard]] static PreviewQuality effective_quality(const RenderSettings& s) noexcept;

private:
    bool checkout_effect_sample(FrameSnapshot& parent, u32 index, u64 frameNumber, LayerImage& out, Mat4& matrix, f32& opacity) noexcept;
    struct CompositeDraw {
        FGTexture texture{};
        Rect      region{};
        Mat4      compFromLayer = Mat4::identity();
        f32       opacity = 1.0f;
        BlendMode blend = BlendMode::Normal;
        /// Borda transparente (antisserrilhado de layer girada) para texturas
        /// de imagem; repetição para o sólido de 1x1, que a borda apagaria.
        u64       sampler = 0;
        /// Camada de ajuste: índice do plano de efeitos em `FrameSnapshot::plans`
        /// (a textura só existe no passe, feita do fundo acumulado).
        u32       adjustPlan = kInvalidIndex;
        /// Id (com sal) da camada que gerou o desenho (ajuste de escopo 2).
        u64       layer = 0;
        /// Copiar fundo: a janela (a camada no tamanho da composição) que
        /// recorta o resultado da camada de ajuste, e o modo do
        /// mask/track_matte.frag (1 alfa, 2 alfa invertido, 3 luma, 4 luma inv.).
        FGTexture windowMatte{};
        u8        windowMode = 0;   ///< 0 = sem janela
        /// Recortada (máscara de recorte): entra no grupo da base como
        /// SOURCE-ATOP — fonte·α_destino + destino·(1 − α_fonte), com a
        /// mistura dela; o alfa do grupo continua o da base.
        bool      clipAtop = false;
        /// Preservar transparência: o mesmo source-atop, com o fundo = a pilha
        /// já composta abaixo (o alfa dela não muda).
        bool      preserveAlpha = false;
        /// AE layers: 2 = amostra bicúbica no layer.frag (RenderLayer::sampleFilter).
        u8        filter = 0;
    };
    /// Os desenhos da pilha → alvo: lotes de blend de hardware (Normal, Add)
    /// no mesmo alvo; modo que lê o fundo ou camada de ajuste = ping-pong.
    /// `isolated`: grupo de recorte — monta sobre transparente (sem a cor de
    /// fundo da composição).
    void composite_draws(FrameSnapshot& snap, FGTexture comp, const TextureDesc& compDesc,
                         const std::vector<CompositeDraw>& draws, EffectBuildContext& ctx,
                         u32 firstDraw = 0, bool isolated = false, FGTexture* streamedBackdrop = nullptr) noexcept;
    /// Camada de ajuste: a entrada dos efeitos (o fundo de agora, `in`) passa
    /// pelos efeitos de TEMPO (`RenderLayer::AdjustTime`): instante trocado,
    /// mistura/optical flow, RGB no tempo, eco, passado (`in.history`).
    void adjust_time_input(const FrameSnapshot& snap, const RenderLayer& layer, u32 target, LayerImage& in,
                           const TextureDesc& compDesc, u64 frameNumber) noexcept;
    /// O resultado dos efeitos de uma camada de ajuste no quadro inteiro: a
    /// geometria dobrada (Transform/Agitar... no fim da pilha) e, se pedido,
    /// a cor de fundo por baixo (o que a geometria descobre mostra o fundo).
    /// Mapa de profundidade numa camada de ajuste: o da foto/vídeo de cima
    /// entre as que ela ajusta, com a conta quadro → px dessa camada.
    [[nodiscard]] DepthMapResult depth_map_below(const DepthMapRequest& request) noexcept;
    [[nodiscard]] FGTexture adjust_full_frame(const LayerImage& fin, const Mat4& fold, f32 opacity, Vec4 under,
                                              const TextureDesc& compDesc, f32 compW, f32 compH) noexcept;
    /// Copiar fundo: o quadro `src` (px da composição) no plano da camada.
    [[nodiscard]] FGTexture copy_background_local(FGTexture src, const RenderLayer& layer, u32 width, u32 height,
                                                  const TextureDesc& compDesc, f32 compW, f32 compH) noexcept;

    /// Textura persistente de planos de vídeo (fallback sem zero-copy): uma
    /// por layer, reaproveitada frame a frame.
    struct PlanarTextures {
        TextureHandle plane[3]{};
        u32 width = 0, height = 0;
        PixelFormat format = PixelFormat::Unknown;
        bool halfP010 = false; ///< exact P010 upload when normalized16 textures are unavailable
        u64 lastFrame = 0;
        u64 contentId = 0;
    };

    // Foto de base das prévias de efeito (sobe na primeira prévia depois de trocada).
    std::vector<u8> previewSrc_;
    u32 previewSrcW_ = 0, previewSrcH_ = 0;
    bool previewSrcDirty_ = false;
    TextureHandle previewSrcTex_{};

    struct ImageTexture {
        TextureHandle texture{};
        u32 width = 0, height = 0;
        u64 lastFrame = 0;
        /// A imagem já no espaço de trabalho (linear, pré-multiplicada) na
        /// densidade da camada: a conversão roda uma vez por tamanho, não a
        /// cada quadro (Fase 8C — eram N passes por quadro com N imagens).
        /// Dois tamanhos: a mesma imagem em duas camadas de escalas diferentes
        /// não se expulsa a cada quadro.
        struct Linear {
            TextureHandle tex{};
            u32 w = 0, h = 0;
            u64 builtFrame = ~0ull;   ///< quadro (do backend) em que o passe foi declarado
            u64 lastFrame = 0;
            FGTexture fg{};           ///< a importação no grafo do quadro `fgFrame`
            u64 fgFrame = ~0ull;
        };
        Linear linear[2];
        /// Nível guardado: 0 = a foto inteira; k = lados divididos por 2^k (só com
        /// mais fotos no quadro do que o orçamento comporta; nunca abaixo do que a
        /// camada mostra na tela). `width/height` continuam os da foto.
        u8 level = 0;
        u64 used = 0;   ///< último preparo (`imagePrepare_`) que pediu a foto
        u64 bytes = 0;  ///< da RGBA8 (com mips, quando tem)
    };
    void destroy_image_linear(ImageTexture& img) noexcept;
    /// O quadro `frameNumber` do backend não chegou a rodar o grafo: solta o que
    /// ele guardou nos caches (a textura existe, mas nada foi desenhado nela).
    void drop_unrecorded_caches(u64 frameNumber) noexcept;
    struct PendingUpload;
    /// Os pixels de `source` até o envio: do cache sem copiar; os outros, copiados.
    [[nodiscard]] static bool hold_upload_pixels(PendingUpload& up, const ImagePixels& source,
                                                 const std::shared_ptr<const ImagePixels>& pixels) noexcept;
    enum class ImageUpload : u8 { Ready, Pending, Missing, Failed };
    /// Textura RGBA8 da foto `key` em `images_` (camada e partícula usam a mesma).
    /// `density` = texels por px da foto que a tela pede. Pending = os pixels
    /// estão vindo do arquivo; Missing = não vêm; Failed = sem memória agora.
    [[nodiscard]] ImageUpload ensure_image_texture(u64 key, const ImagePixels* px, u32 width, u32 height, f32 density,
                                                   u64 frameNumber, const char* debugName) noexcept;
    void note_image_use(ImageTexture& img) noexcept;
    /// Fotos na GPU acima do orçamento: saem as que ficaram mais tempo sem uso.
    void collect_images(u64 frameNumber) noexcept;
    /// Com mais fotos visíveis do que cabem: as que estão inteiramente atrás de
    /// uma foto opaca não são lidas nem enviadas. Vazio = nada a pular.
    void find_covered_images(const Composition& comp, FrameIndex time, f64 compositionTime,
                             const ImagePixels* (*imageLookup)(void*, AssetId), void* imageCtx,
                             const std::vector<u64>& mattes, std::vector<u8>& covered) const noexcept;
    u64 imageBudget_ = 512ull << 20;
    u64 imagePrepare_ = 0;        ///< preparos de quadro (raiz)
    u64 imageFrameBytes_ = 0;     ///< bytes das fotos usadas neste preparo
    u32 imageEvictions_ = 0;
    u32 imageLinearHits_ = 0, imageLinearBuilds_ = 0;
public:
    /// Imagens: conversões reaproveitadas / feitas (testes e HUD).
    void image_cache_stats(u32& hits, u32& builds) const noexcept { hits = imageLinearHits_; builds = imageLinearBuilds_; }
    /// Quanto as texturas das fotos podem ocupar na GPU (RGBA8 e as versões
    /// lineares). Acima disso saem as que não aparecem há mais tempo.
    void set_image_budget(u64 bytes) noexcept { imageBudget_ = std::max<u64>(bytes, 16ull << 20); }
    struct ImageTextureStats { u32 textures = 0; u32 reduced = 0; u32 evictions = 0; u64 bytes = 0; u64 budget = 0; };
    [[nodiscard]] ImageTextureStats image_texture_stats() const noexcept;
private:

    struct LutTexture {
        TextureHandle texture{};
        u64 lastFrame = 0;
    };

    struct PendingUpload {
        TextureHandle texture{};
        std::vector<u8> data;
        /// Foto do projeto: segura os pixels do cache até o envio, sem copiar.
        std::shared_ptr<const ImagePixels> image;
        [[nodiscard]] const u8* bytes() const noexcept { return image ? image->rgba.data() : data.data(); }
        [[nodiscard]] usize size() const noexcept { return image ? image->rgba.size() : data.size(); }
        u32 bytesPerRow = 0;
        bool mips = false;   ///< gera a cadeia de mips depois de subir o nível 0
    };

    void fill_scene_context(const Composition& comp, FrameIndex time, FrameSnapshot& out, const scene3d::SceneCamera& camera) noexcept;
    /// Camadas do snapshot → alvo (fonte, efeitos, desfoque, composição). As
    /// pré-composições entram antes, cada uma no seu alvo (recursivo).
    void compose_layers(FrameSnapshot& snap, FGTexture comp, const TextureDesc& compDesc, u64 frameNumber,
                        std::vector<CompositeDraw>& draws, u32 depth) noexcept;
    [[nodiscard]] bool build_cut_transition(EffectBuildContext& ctx, const cut_transition::Sample& cut,
                                            const LayerImage& plate, FGTexture target) noexcept;
    void compose_layers_content(FrameSnapshot& snap, FGTexture comp, const TextureDesc& compDesc, u64 frameNumber,
                                std::vector<CompositeDraw>& draws, u32 depth) noexcept;
    [[nodiscard]] bool compose_nested_target(const FrameSnapshot& parent, u32 index, u64 frameNumber) noexcept;
    [[nodiscard]] bool build_source(const RenderLayer& layer, u32 layerIndex, bool hasEffects,
                                    LayerImage& out, std::vector<FrameRef>& framesUsed,
                                    u64 frameNumber, u32 glyphSet = kInvalidIndex,
                                    FGTexture* pluginDepth = nullptr) noexcept;
    [[nodiscard]] FGTexture merge_plugin_depth(FGTexture first, FGTexture second, bool half,
                                                FGTexture target = {}) noexcept;
    [[nodiscard]] bool build_video_source(const RenderLayer& layer, u32 layerIndex, u32 w, u32 h,
                                          FGTexture target, u64 frameNumber, DecodedFrame* frame) noexcept;
    [[nodiscard]] bool build_video_source(const RenderLayer& layer, u32 layerIndex, u32 w, u32 h,
                                          FGTexture target, u64 frameNumber) noexcept;
    /// Imagem da camada × cobertura das máscaras (cobertura em cache por camada).
    void apply_masks(const RenderLayer& layer, LayerImage& img, u64 frameNumber) noexcept;
    /// O desenho da camada sozinho num alvo do tamanho da composição.
    [[nodiscard]] FGTexture draw_to_comp(const CompositeDraw& d, const TextureDesc& compDesc, f32 compW, f32 compH,
                                         const char* name) noexcept;
    void flush_uploads() noexcept;
    void configure_scene_quality(const scene3d::SceneFrame& group) noexcept;
    struct StagedSceneTarget {
        const FrameSnapshot* owner = nullptr;
        u32 scene = 0;
        TextureHandle texture{};
        TextureHandle depth{};
        u64 pendingFrame = 0;
    };
    [[nodiscard]] Status render_staged_scene_targets(const FrameSnapshot&, const RenderSettings&,
        u32 width, u32 height, std::span<StagedSceneTarget> targets,
        FrameStats& stats, RenderTimings& timings) noexcept;
    [[nodiscard]] Status render_bounded_scene_exposures(const FrameSnapshot&, const RenderSettings&,
        u32 width, u32 height, std::span<TextureHandle> textures,
        FrameStats& stats, RenderTimings& timings) noexcept;
    [[nodiscard]] Status render_segmented_graph(const RenderSettings&, FrameBegin&,
        RenderTimings&, bool& frameOpen, u32 passesPerSegment) noexcept;
    struct PreviewFrame;
    struct RenderCompletion {
        FrameBegin frame{};
        FrameStats exposureStats{};
        HeavyStats stagedStats{};
        PreviewFrame* cached = nullptr;
        std::span<StagedSceneTarget> targets{};
        u64 effectsBefore = 0, began = 0, buildFrame = 0;
        u32 width = 0, height = 0;
        bool offscreen = false;
    };
    struct PendingPreviewGraph {
        bool active = false, initial = false;
        u32 nextPass = 0;
        u64 waitingFrame = 0, started = 0;
        u64 activeRecordNs = 0;
        FrameSnapshot* snapshot = nullptr;
        RenderSettings settings{};
        RenderCompletion completion{};
        RenderTimings timings{};
        std::unique_ptr<TextureHandle[]> exposureTextures;
        u32 exposureCount = 0;
        std::unique_ptr<StagedSceneTarget[]> stagedTargets;
        u32 stagedCount = 0;
    } previewGraph_;
    [[nodiscard]] Status finish_render(FrameSnapshot&, const RenderSettings&, const OffscreenTarget*,
        Status, bool frameOpen, RenderCompletion&, FrameStats&, RenderTimings&) noexcept;
    void release_preview_graph_scope() noexcept;
    void collect_resources(u64 frameNumber) noexcept;
    void read_timings(RenderTimings& t) noexcept;

    GPUBackend* backend_ = nullptr;
    void shutdown_impl(bool gpuDone) noexcept;
    void release_project_resources_impl(bool gpuDone) noexcept;
    const EffectRegistry* effects_ = nullptr;
    EffectTypeId posterizeType_ = 0, echoType_ = 0, rgbTimeType_ = 0, lowFpsType_ = 0;
    EffectTypeId randomEditsType_ = 0;   ///< Edições aleatórias: trechos embaralhados (0.2.7)
    EffectTypeId motionDetectType_ = 0;   ///< Detectar movimento: a fonte em t − atraso
    EffectTypeId datamoshType_ = 0;       ///< Datamosh: a fonte presa por "Quadros segurados"
    EffectTypeId timeSliceType_ = 0;      ///< TimeSlice: uma faixa por instante
    EffectTypeId wideTimeType_ = 0;       ///< Tempo amplo: média de instantes (0.3.0)
    /// TimeSlice em vídeo: o quadro de cada faixa já convertido, por (camada,
    /// instante da fonte). O decoder segura poucos quadros ao mesmo tempo; as
    /// faixas precisam de até 64. De um quadro para o seguinte quase todas se
    /// repetem, então em regime só um quadro novo é decodificado por quadro.
    struct SliceTexture {
        u64 layer = 0; i64 us = 0; TextureHandle tex{}; u32 w = 0, h = 0; u64 lastFrame = 0;
        FGTexture fg{}; u64 fgFrame = ~0ull;   ///< importada neste quadro do grafo
        u64 created = 0;                        ///< quadro em que a conversão foi gravada
    };
    std::vector<SliceTexture> sliceCache_;
    /// 18/12/2026 (otimização geral): o resultado dos efeitos de cada camada da
    /// composição atual, guardado entre quadros da prévia. Mexer numa camada
    /// refaz só ela; as outras (com a mesma época, instante, matriz, fonte e
    /// valores) reusam a textura. Uma entrada por camada; LRU por orçamento.
    struct LayerFxCacheEntry {
        u64 key = 0;            ///< chave do resultado guardado em `tex`
        TextureHandle tex{};
        TextureDesc desc{};
        LayerImage image{};     ///< região/tamanho do resultado (textura do grafo trocada)
        u64 lastFrame = 0;
        FGTexture fg{}; u64 fgFrame = ~0ull;
        u64 pendingKey = 0;     ///< gravado neste quadro; vale só quando a GPU termina
    };
    std::vector<u64> layerFxCachePending_;
    void settle_layer_fx_cache(bool ok) noexcept;
    std::unordered_map<u64, LayerFxCacheEntry> layerFxCache_;
    u64 layerFxCacheEpoch_ = 0;     ///< deste quadro (0 = desligado)
    i64 layerFxLastTime_ = -1;      ///< instante do quadro anterior (grava só ao repetir)
    u64 layerFxLastComp_ = 0;
    u64 layerFxCacheSalt_ = 0;      ///< qualidade/composição deste quadro
    bool layerFxCacheStore_ = false; ///< este quadro grava (tela parada); senão só lê
    u64 layerFxCacheBudget_ = 96ull << 20;
    u64 layerFxCacheBytes_ = 0;
    u32 layerFxCacheHits_ = 0, layerFxCacheStores_ = 0;
    [[nodiscard]] u64 layer_fx_cache_key(const FrameSnapshot& snap, u32 index, const LayerImage& src) const noexcept;
    /// Cena 3D inteira (sem planos, partículas nem textura de camada): tudo o que o
    /// passe desenha entra na chave; a época global cobre o resto.
    [[nodiscard]] u64 scene_cache_key(const scene3d::SceneFrame& scene, u32 group) const noexcept;
    /// Copia `image` para a textura persistente da entrada (vale quando o quadro
    /// termina). Devolve a textura do grafo a usar no lugar (inválida = não guardou).
    FGTexture store_layer_fx_cache(LayerFxCacheEntry& entry, u64 mapKey, u64 key, FGTexture image,
                                   EffectBuildContext& ctx, u64 frameNumber) noexcept;
    static constexpr u64 kSceneCacheTag = 0xA3D0000000000000ull;
    void trim_layer_fx_cache(u64 frameNumber, bool all) noexcept;
    mutable std::mutex sliceMutex_;
    u64 sliceGraphFrame_ = ~0ull;   ///< quadro do grafo que gravou as faixas mais novas
    u64 sliceSalt_ = 0;             ///< planos de CPU próprios para a conversão de uma faixa
    u64 sliceCacheBudget_ = 384ull << 20;   ///< teto das faixas guardadas (set_slice_cache_budget)
    bool sliceApprox_ = false;      ///< este quadro desenhou faixa aproximada (o instante ainda não chegou)
    [[nodiscard]] bool has_slice_texture(u64 layer, i64 us) const noexcept;
    void release_slice_cache(bool destroy) noexcept;
    /// Aprimorar: a textura do vizinho `slot` de uma camada de vídeo no tamanho
    /// `w`×`h` — o quadro exato vira textura persistente no MESMO cache das
    /// faixas do TimeSlice (chave camada + instante), o aproximado é transitório.
    [[nodiscard]] FGTexture neighbor_video_texture(const RenderLayer& layer, u32 layerIndex,
                                                   const RenderLayer::NeighborSample& n, u32 slot, u32 w, u32 h,
                                                   u64 frameNumber) noexcept;
    /// Retime óptico "Substituir quadros duplicados": a assinatura de luma 32×18
    /// de cada quadro da fonte (soma de 2×2 amostras do plano Y por célula, em
    /// quartos de código), calculada uma vez por quadro e guardada por asset +
    /// instante.
    static constexpr u32 kSignatureCells = 32 * 18;
    struct FrameSignature {
        i64 pts = 0;
        u64 used = 0;
        u16 luma[kSignatureCells]{};
    };
    struct SignatureTrack {
        std::unordered_map<i64, FrameSignature> frames;   ///< por instante (referências estáveis)
        u64 clock = 0;
    };
    std::unordered_map<u64, SignatureTrack> signatures_;
    /// A assinatura do quadro (calcula e guarda se ainda não existe); nula se
    /// o quadro não tem pixels legíveis na CPU.
    [[nodiscard]] const FrameSignature* frame_signature(u64 asset, i64 pts, DecodedFrame* frame) noexcept;
    [[nodiscard]] const FrameSignature* find_signature(u64 asset, i64 pts) noexcept;
    /// Dois quadros iguais para a sensibilidade (0..100) do Retime óptico.
    [[nodiscard]] static bool signatures_match(const FrameSignature& a, const FrameSignature& b, f32 sensitivity) noexcept;
    ShaderLibrary shaders_;
    scene3d::SceneRenderer scene3d_;
    scene3d::PoseWorkspace poseWorkspace_;
    struct StaticPoseEntry {
        std::weak_ptr<const scene3d::SceneAsset> owner;
        std::shared_ptr<const scene3d::SceneInstance> pose;
        u64 bytes = 0, used = 0;
    };
    std::unordered_map<const scene3d::SceneAsset*, StaticPoseEntry> staticPoses_;
    u64 staticPoseBytes_ = 0, staticPoseUse_ = 0;
    std::shared_ptr<const scene3d::SceneInstance> static_model_pose(const std::shared_ptr<const scene3d::SceneAsset>& asset);
    ModelLookup modelLookup_ = nullptr;
    HdriLookup hdriLookup_ = nullptr;
    CubeLookup cubeLookup_ = nullptr;
    void* cubeCtx_ = nullptr;
    void* hdriCtx_ = nullptr;
    void* modelCtx_ = nullptr;
    FrameGraph graph_;
    TransientTexturePool pool_;
    u64 failedGraphFrame_ = 0;
    Arena arena_{64 * 1024};

    std::vector<CompositeDraw> draws_;
    std::vector<FrameRef> framesInFlight_;
    /// Percurso dos snapshots (raiz + pré-composições) nos uploads do quadro:
    /// listas reaproveitadas — eram 6 alocações por quadro (Fase 8C).
    std::vector<FrameSnapshot*> snapAll_, snapStack_;
    std::unordered_map<u64, PlanarTextures> planar_;   ///< por LayerId empacotado
    /// 0.5.4: o último quadro de vídeo que cada camada mostrou na PRÉVIA (por
    /// LayerId de render empacotado). Quando o decoder dela some ou ainda não
    /// entregou nada (recusado, reabrindo, trocando para o proxy), a camada
    /// continua com ele em vez de virar transparência. Quase sempre é o mesmo
    /// FrameRef que o cache da fonte já segura; sai logo após a camada
    /// deixar de participar no preparo, no trim e ao trocar de projeto.
    struct HeldVideoFrame {
        FrameRef frame;
        VideoStreamInfo info{};
        PreviewVideoStep step{};
        i64 frameUs = 0;
        u64 asset = 0;
        u64 lastFrame = 0;
    };
    std::unordered_map<u64, HeldVideoFrame> heldVideo_;
    // Texto na GPU: atlas de glifos (R8) e o buffer de glifos do quadro (anel).
    TextureHandle glyphAtlas_{};
    u64 glyphAtlasGen_ = 0;
    u64 glyphAtlasRev_ = 0;   ///< text::glyph_atlas_revision() já enviada a glyphAtlas_ (por renderer)
    static constexpr u32 kGlyphRing = 4;
    BufferHandle glyphBuf_[kGlyphRing]{};
    usize glyphCap_[kGlyphRing]{};
    u32 glyphSlot_ = 0;
    BufferHandle glyphFrameBuf_{};
    void upload_glyphs(FrameSnapshot& snap) noexcept;
    // Máscaras: o buffer de arestas do quadro (anel) e a cobertura em cache por
    // camada — duas texturas alternadas, como o optical flow.
    BufferHandle maskBuf_[kGlyphRing]{};
    usize maskCap_[kGlyphRing]{};
    u32 maskSlot_ = 0;
    BufferHandle maskFrameBuf_{};
    void upload_masks(FrameSnapshot& snap) noexcept;
    struct MaskCache {
        TextureHandle tex[2]{};
        u64 key[2]{0, 0};
        u32 width = 0, height = 0;
        u32 next = 0;
        u64 lastFrame = 0;
    };
    std::unordered_map<u64, MaskCache> maskCache_;
    u32 maskHits_ = 0, maskMisses_ = 0;
    // Malhas vetoriais: o mesmo anel de buffers do quadro que os glifos.
    BufferHandle vecBuf_[kGlyphRing]{};
    usize vecCap_[kGlyphRing]{};
    u32 vecSlot_ = 0;
    BufferHandle vecFrameBuf_{};
    void upload_vectors(FrameSnapshot& snap) noexcept;
    // Partículas (8.2): o histórico do quadro (binding 16), no mesmo anel.
    BufferHandle particleBuf_[kGlyphRing]{};
    usize particleCap_[kGlyphRing]{};
    u32 particleSlot_ = 0;
    BufferHandle particleFrameBuf_{};
    void upload_particle_history(FrameSnapshot& snap) noexcept;
    /// Push do particles.vert para a subamostra `sub` da camada.
    [[nodiscard]] ParticlePush particle_push(const RenderLayer& layer, u32 sub, f32 weight) const noexcept;
    /// Desenhos das partículas 3D do grupo no passe da cena, com a câmera e o
    /// deslocamento de tempo do (sub)quadro `frame`. Memória da arena.
    [[nodiscard]] u32 scene_particle_draws(const scene3d::SceneFrame& group, const scene3d::SceneFrame& frame,
                                           scene3d::SceneParticleDraw*& out) noexcept;
    /// Monta `rl.particle` e o bloco do histórico em `out.particleData`
    /// (render/ParticleScene.cpp). Sem cena 3D, espaço mundo, emissão animada
    /// nem desfoque: flags = 0 e nada muda no 2D de sempre.
    void prepare_particle_space(const Composition& comp, const Layer& l, FrameIndex local, const RenderSettings& settings,
                                bool in3d, RenderLayer& rl, FrameSnapshot& out) const noexcept;
    /// O quad indexado das partículas (6 índices u16), criado uma vez.
    [[nodiscard]] bool particle_quad_ready() noexcept;
    /// Malha vetorial por camada: refeita só quando a chave (grupos avaliados +
    /// densidade) muda — camada parada não retriangula a cada quadro.
    struct VectorCacheEntry { u64 key = 0; u64 lastFrame = 0; std::vector<Vec4> verts, paints; Vec2 min{}, max{}; };
    std::unordered_map<u64, VectorCacheEntry> vectorCache_;
    std::atomic<u64> rigSetupLayer_{0};
    /// Cache do optical flow por camada: duas texturas alternadas (a que um
    /// quadro em voo lê nunca é a que o próximo escreve), cada uma com o par
    /// de quadros da fonte que a gerou.
    struct FlowCache {
        TextureHandle tex[2]{};
        u64 key[2]{0, 0};
        /// 1.0.3: o par de quadros (pts) de cada slot — o anterior dá o
        /// contexto no tempo do seguinte (flow_temporal.frag).
        i64 ptsA[2]{-1, -1}, ptsB[2]{-1, -1};
        u32 width = 0, height = 0;
        u32 next = 0;
        u64 lastFrame = 0;
    };
    std::unordered_map<u64, FlowCache> flowCache_;
    u32 flowHits_ = 0, flowMisses_ = 0;
    f32 heavyScale_ = 1.0f;
    PreviewQuality quality_{};
    HeavyQuality heavyQ_{};
    HeavyStats heavyStats_{};
    u32 glyphRasterSeen_ = 0, glyphResetSeen_ = 0;   ///< leitura anterior de text::glyph_atlas_stats
    BufferHandle particleQuad_{};                      ///< 6 índices u16 do quad (partículas indexadas)
    // --- Aurea Particular 8.2: dados extras (render/ParticleExtras) -----------
    // Isolado do caminho 3D/histórico: o prepare monta o cabeçalho e o
    // desenho 2D sobe o buffer da camada (binding AUREA_DATA).
    particles::StaticCache particleStatics_;
    particles::GpuBuffers particleExtraBufs_;
    /// Prepare: o cabeçalho do quadro da camada de partículas (e a textura
    /// da partícula na GPU, se houver). Nada muda sem recurso em uso.
    void prepare_particle_extras(const Composition& comp, const Layer& layer, const ParticleData& pd, FrameIndex time,
                                 const ImagePixels* (*imageLookup)(void*, AssetId), void* imageCtx, u64 frameNumber,
                                 LayerId rid, LayerSource& src) noexcept;
    /// Desenho: sobe o cabeçalho (e o estático, se mudou) e devolve o que o
    /// passe liga. `on` falso = o shader fica no caminho de antes.
    struct ParticleExtrasBind {
        bool on = false;
        BufferHandle buffer{};
        u32 headerBase = 0;
        TextureHandle texture{};   ///< imagem da partícula (RGBA8 sRGB, alfa reto)
        bool mesh = false;
        u32 meshVertices = 0;
    };
    [[nodiscard]] ParticleExtrasBind particle_extras_bind(const LayerSource& src, u64 frameNumber) noexcept;
    /// Escreve o bloco 19 (extras) do bloco de parâmetros a partir do bind.
    static void particle_extras_params(const ParticleExtrasBind& b, Vec4* params) noexcept;
    /// Orçamento do cache do optical flow (texturas residentes, todas as camadas).
    u64 flowCacheBudget_ = 48ull << 20;
    void trim_flow_cache(u64 keepLayer, u64 incomingBytes) noexcept;
    /// Planos de cada grupo 3D do snapshot sendo composto (camadas 2D na cena).
    std::vector<std::vector<scene3d::ScenePlane>> groupPlanes_;
    std::vector<scene3d::ScenePlane> blurPlanes_;   ///< planos de um sub-quadro do desfoque 3D
    bool flowCacheEnabled_ = true;   ///< do quadro sendo renderizado (RenderSettings::heavyScale)
    bool motionBlurCropEnabled_ = true;
    bool boundedTextSurfaceEnabled_ = true;
    [[nodiscard]] FGTexture video_flow(u64 layerKey, u64 pairKey, FGTexture a, FGTexture b, u32 w, u32 h, f32 baseSide, u32& baseW, u32& baseH,
                                       u64 frameNumber, u8 quality = 1, i64 ptsA = -1, i64 ptsB = -1,
                                       const FlowControls& ctl = {}) noexcept;
    /// Retime óptico "Neural (IA)": o quadro do meio pela rede (RIFE), montado
    /// na GPU. Falso = sem rede para este par agora (o chamador usa a GPU).
    [[nodiscard]] bool neural_interpolate(const RenderLayer& layer, u64 pairKey, FGTexture a, FGTexture b, FGTexture target) noexcept;
    std::unique_ptr<NeuralRetime> neural_;
    /// O campo da rede na GPU, um par por camada do quadro: o envio entra na
    /// lista de comandos antes de TODOS os passes, então duas camadas no mesmo
    /// par liam as duas o campo da última.
    struct NeuralTextures { TextureHandle flow{}, mask{}; u32 width = 0, height = 0; u64 key = 0, lastFrame = 0, layer = 0; f32 validU = 1.0f, validV = 1.0f; };
    std::vector<NeuralTextures> neuralTex_;
    std::unordered_map<u64, u8> neuralTracking_;   ///< rastreio de cada camada no último quadro
    u64 neuralAskFrame_ = ~0ull;
    u32 neuralAsked_ = 0;                          ///< pedidos à rede no quadro neuralAskFrame_
    bool cacheOnlyFrame_ = false;                  ///< quadro adiantado para o cache da prévia
    void (*neuralReadyFn_)(void*) = nullptr;
    void* neuralReadyCtx_ = nullptr;
public:
    /// Acertos/erros do cache do optical flow (testes e HUD).
    void flow_cache_stats(u32& hits, u32& misses) const noexcept { hits = flowHits_; misses = flowMisses_; }
    /// Benchmark: sem cache, todo quadro calcula o fluxo.
    void set_flow_cache_enabled(bool on) noexcept { flowCacheEnabled_ = on; }
    /// Retime óptico Neural na prévia parada: chamado (na thread da rede) quando
    /// um quadro da rede fica pronto — a tela pede um novo quadro.
    void set_neural_ready_callback(void (*fn)(void*), void* ctx) noexcept;
    /// Optimization toggle for pixel-equivalence tests and memory benchmarks.
    void set_motion_blur_crop_enabled(bool on) noexcept { motionBlurCropEnabled_ = on; }
    void set_bounded_text_surface_enabled(bool on) noexcept { boundedTextSurfaceEnabled_ = on; }
    /// Coberturas de máscara reaproveitadas / rasterizadas (testes e HUD).
    void mask_cache_stats(u32& hits, u32& misses) const noexcept { hits = maskHits_; misses = maskMisses_; }
private:
    std::unordered_map<u64, ImageTexture> images_;     ///< por AssetId empacotado
    /// Imagens do "Trocar textura 3D" na GPU (sRGB com mips, o formato das
    /// texturas de cor dos modelos), por AssetId empacotado.
    std::unordered_map<u64, ImageTexture> sceneImages_;
    /// A imagem `key` pronta para cobrir uma parte 3D (sobe na 1ª vez).
    [[nodiscard]] TextureHandle scene_image_texture(u64 key, const ImagePixels* px, u64 frameNumber) noexcept;
    std::unordered_map<u64, LutTexture> luts_;         ///< por hash da curva
    std::vector<u64> meshDataKeys_;                    ///< data_texture em luts_, da mais velha à mais nova
    // --- Espectro de áudio (EffectResources::audio_spectrum) ----------------
    // A textura de um quadro é função pura de (asset, amostra central, faixas,
    // ganho): a chave é isso. Blocos decodificados na hora, num cache próprio
    // (o do playback pertence ao motor e anda com o alto-falante).
    std::unordered_map<u64, LutTexture> spectra_;
    std::unique_ptr<audio::AudioBlockCache> spectrumBlocks_;
    VideoSourceFactory* spectrumFactory_ = nullptr;
    // --- Forma de onda / Espectro de áudio (EffectResources::audio_analysis) --
    // Texturas em `spectra_` (a mesma vida). O fluxo dos efeitos de áudio de
    // cada instância continua de um quadro para o seguinte (sem pré-rolagem
    // a cada quadro tocando); preview e export em estados separados.
    audio::AudioBlockCache* sharedAudio_ = nullptr;
    std::string (*audioResolve_)(void*, const std::string&) = nullptr;
    void* audioResolveCtx_ = nullptr;
    std::unique_ptr<audio::AudioBlockCache> ownAudio_;
    VideoSourceFactory* ownAudioFactory_ = nullptr;
    struct AudioVizState {
        std::shared_ptr<audio::MixState> mix;
        u64 lastFrame = 0;
    };
    std::unordered_map<u64, AudioVizState> audioViz_;
    std::unordered_map<u64, f32> audioPeaks_;   ///< faixa mais forte de cada espectro guardado
    // --- Mapa de profundidade (EffectResources::depth_map) ------------------
    // O serviço calcula uma vez por quadro-fonte; aqui ficam a textura R16F
    // 256×256 de cada quadro (como os espectros) e, por instância do efeito,
    // os limites suavizados no tempo (preview e export em estados separados).
    struct DepthState {
        u64 frameKey = 0;       ///< quadro-fonte que o estado já absorveu
        u64 asset = 0;
        i64 frame = 0;
        i64 sourceTimeUs = -1;
        f32 lo = 0.0f, hi = 1.0f;         ///< limites crus, suavizados
        f32 texLo = 0.0f, texHi = 1.0f;   ///< os mesmos, no espaço da textura de `frameKey`
        u64 lastFrame = 0;
    };
    std::shared_ptr<ai::DepthMapService> depth_;
    std::shared_ptr<ai::DepthMapService> foreground_;
    std::shared_ptr<ai::RotoService> roto_;   ///< shared_ptr: tipo incompleto aqui
    u64 cutoutViewTrack_ = 0;
    u32 cutoutViewOverride_ = 0;
    [[nodiscard]] DepthMapResult roto_map(const DepthMapRequest& request,
                                          const std::vector<ai::RotoStroke>& strokes) noexcept;
    std::shared_ptr<ai::BgRemoveService> bg_;      ///< Remover fundo (nulo até o primeiro pedido)
    std::shared_ptr<ai::BgMatteStore> bgStore_;    ///< do motor (prévia + export + arquivo)
    [[nodiscard]] DepthMapResult bg_map(const DepthMapRequest& request) noexcept;
    std::string foregroundModelDirectory_;
    std::unordered_map<u64, LutTexture> depthTex_;     ///< por quadro-fonte
    /// Recortes refinados do Roto (R8/RGBA8 na resolução do quadro, até 8 MB
    /// cada em 1080p): poucos vivos — o do quadro e os vizinhos de agora.
    std::unordered_map<u64, LutTexture> rotoRefinedTex_;
    static constexpr usize kRotoRefinedTexturesKept = 3;
    std::unordered_map<u64, DepthState> depthState_;   ///< por (camada, efeito, export?)
    void release_depth(bool destroyTextures) noexcept;
    [[nodiscard]] DepthMapResult depth_map_preview() noexcept;
    /// Falso durante um quadro de prévia que não é a foto parada (ver depth_map_preview).
    bool previewDepthFromPhoto_ = true;
    /// Um quadro de prévia de efeito. O padrão é a prévia estática de sempre.
    struct PreviewFrameSpec {
        bool comparison = false;
        bool effectOnly = false;     ///< com `comparison`: o quadro inteiro é o depois (opaco)
        bool pluginAdmission = false;
        bool allowTemporal = false;  ///< sequência: temporal/global entram
        bool sourceOnly = false;     ///< devolve só a cena (captura da cartela/foto)
        bool forcePlate = false;     ///< ignora a foto: a cartela do shader
        const u8* source = nullptr;  ///< cena da CPU (RGBA8 sRGB, width×height); nula = foto/cartela
        const u8* history = nullptr; ///< a cena num instante passado (efeito com histórico)
        const u8* result = nullptr;  ///< resultado temporal pronto (o efeito não roda)
        const u8* neighbors[kMaxTemporalNeighbors]{};
        i32 neighborOffsets[kMaxTemporalNeighbors]{};
        u32 neighborCount = 0;
        i64 localTime = 0;
        f32 clipProgress = 0.0f;
        f32 sweep = std::numeric_limits<f32>::quiet_NaN();   ///< 0..1 da varredura; NaN = sem
        /// Os valores do preset no lugar dos de demonstração (miniatura de look).
        const EffectPreset* preset = nullptr;
        const EffectThumbTuning* tuning = nullptr;   ///< cena e valores próprios da imagem do catálogo
    };
    [[nodiscard]] Status render_effect_preview_impl(const EffectRegistry& effects, EffectTypeId type, u32 width,
                                                    u32 height, const PreviewFrameSpec& spec,
                                                    std::vector<u8>& outRgba) noexcept;
    u32 collect_depth(u64 frameNumber, u64 idleFrames) noexcept;
    /// O `prepare` em curso: de onde vêm os pixels das imagens e se é export.
    const ImagePixels* (*planImageLookup_)(void*, AssetId) = nullptr;
    void* planImageCtx_ = nullptr;
    bool planFinal_ = false;
    bool planPlayback_ = false;      ///< prepare() em DecodeMode::Playback (tocando)
    bool planDeferLocalAi_ = false;
    bool lightOpen_ = false;
    bool planWaitImages_ = false;   ///< RenderSettings::waitImages do quadro
    u32 imagesPending_ = 0;         ///< fotos a caminho neste preparo (entram em `missingVideoFrames`)
    /// Os pixels de `px` para quem os lê na CPU (mapas da IA). nullptr = a
    /// caminho (o quadro volta quando chegarem) ou a foto não existe.
    [[nodiscard]] const u8* image_rgba(const ImagePixels* px, std::shared_ptr<const ImagePixels>& hold) noexcept;
    u32 localAiPending_ = 0;
    /// A composição, o projeto, a mídia e o instante do `prepare` em curso
    /// (aninhado numa pré-composição, os dela). Só valem durante o prepare.
    const Composition* planComp_ = nullptr;
    LiveHair planHair_{};   ///< RenderSettings::liveHair do quadro em preparo
    const Project* planProject_ = nullptr;
    MediaManager* planMedia_ = nullptr;
    FrameIndex planTime_{0};
    u32 effectSampleCount_ = 0;
    u32 effectSourceDepth_ = 0;
    std::map<std::vector<u64>, std::map<i64,u32>> effectVideoSlots_;
    std::map<std::array<u64,4>,LayerImage> effectVideoImages_;
    /// Copiar fundo: a camada cujo plano do FUNDO (os efeitos depois do Copiar
    /// fundo) está sendo planejado agora. Como numa camada de ajuste, o plano
    /// é o da composição (Repetição no caminho, mapa de profundidade...), ou o
    /// plano da camada quando o fundo roda nele: `compSpaceFromHost_` leva esse
    /// plano à composição.
    const Layer* compSpaceHost_ = nullptr;
    Mat4 compSpaceFromHost_ = Mat4::identity();
    std::vector<PendingUpload> uploads_;
    [[nodiscard]] TextureHandle cache_data_texture(u64 key, const Vec4* texels, u32 width, u32 height, bool uploadNow) noexcept;
    std::unordered_map<u64, u64> textKeys_;   ///< chave sintética da camada de texto → chave dos pixels
    bool incomplete_ = false;   ///< o último quadro deixou camada de fora (recurso pendente)
    /// Relatório #5: a tela já mostrou um quadro completo da prévia (o que segurar) e
    /// quantos incompletos seguidos ficaram retidos no lugar dele (teto: não congela).
    bool presentedComplete_ = false;
    u32 heldIncomplete_ = 0;
    std::unique_ptr<plugins::SimulationCache> simulations_;
    bool simulationPending_ = false;
    [[nodiscard]] Status prepare_simulations(FrameSnapshot& snapshot, const RenderSettings& settings) noexcept;
    Status* effectFailureSink_ = nullptr;
    bool preparingEffects_ = false;
    const char* incompleteFile_ = nullptr;
    u32 incompleteLine_ = 0;
    bool unavailable_ = false;  ///< take_unavailable: deixou de fora algo que nunca chega
    bool memoryShort_ = false;  ///< take_memory_short
    const char* unavailableFile_ = nullptr;
    u32 unavailableLine_ = 0;
    u32 reductions_ = 0;          ///< RenderReduction (take_reductions)   ///< degrau da escada (0 = nenhum; 1 = sem desfoque)
    void mark_incomplete(const char* file, u32 line) noexcept { incomplete_ = true; ++incompleteMarks_; incompleteFile_ = file; incompleteLine_ = line; }
    /// 1.2.2 (Retime óptico / Time Remap com mistura lentos desde a 1.2.0): quantas
    /// marcas de incompleto o quadro tem e quantas são só "o A na tela, o B do par
    /// ainda chegando". Esse quadro mostra a imagem inteira (o A): continua fora do
    /// cache de prévia, mas a tela não o descarta como o vídeo sem quadro (Relatório #5).
    u32 incompleteMarks_ = 0, pairWaitMarks_ = 0;
    void mark_unavailable(const char* file, u32 line) noexcept { unavailable_ = true; unavailableFile_ = file; unavailableLine_ = line; }
    void mark_incomplete_memory(const char* file, u32 line) noexcept { mark_incomplete(file, line); memoryShort_ = true; }
    bool videoSourceFailed_ = false; ///< principal source could not supply GPU pixels for this frame
    struct PreviewFrame { i64 time = -1; TextureHandle texture{}; bool complete = false; u64 used = 0, gpuFrame = 0; };
    std::vector<PreviewFrame> previewFrames_;
    u64 previewCacheBudget_ = 0, previewCacheKey_ = 0, previewCacheUse_ = 0;
    bool lowMemoryDevice_ = false;   ///< set_low_memory_device
    bool exportSceneMemoryReduced_ = false;   ///< reduce_export_scene_memory
    SceneExposureSampling exportSceneSampling_{};   ///< set_export_scene_sampling
    bool exportSceneSamplingSet_ = false;
    u32 exportRetryBlurCap_ = 0;                    ///< set_export_retry_blur_cap
    u32 sceneExposureBatchCap_ = 0;                 ///< scene_exposure_batch_cap
    u64 sceneExposureSampleNs_ = 0;                 ///< 1.1.4: custo medido de uma amostra 3D (0 = ainda não)
    // 1.1.4: quadro do backend em cada uma das últimas chamadas de
    // collect_resources (uma por quadro de saída): a idade dos modelos 3D conta
    // quadros de SAÍDA, não envios (lotes de motion blur avançam o backend).
    std::array<u64, 256> collectFrames_{};
    u64 collectCalls_ = 0;
    TemporalReconstruction temporalPreview_;
    u64 temporalBudget_ = 32ull << 20;
    u64 previewCacheRevision_ = 0, previewCacheComposition_ = 0;
    const Project* warmupProject_ = nullptr;
    u64 warmupScanRevision_ = 0;
    bool flowPipelinesQueued_ = false;
    u32 previewCacheCapacity_ = 0;
    bool previewCacheHit_ = false;
    void publish_preview_buffer_ranges() noexcept;
    mutable std::mutex previewRangesMutex_;
    std::array<i64, kPreviewCacheMaxFrames * 2> previewRangePairs_{};
    u32 previewRangeCount_ = 0;
    u64 previewRangeRevision_ = 0, previewRangeComposition_ = 0;
    std::vector<GpuTiming> timingScratch_;
    u32 lastGpuPasses_ = 0;

    const std::vector<scene3d::SceneFrame>* currentScenes_ = nullptr;
    std::span<const TextureHandle> boundedSceneTextures_{};
    std::span<const StagedSceneTarget> stagedSceneTargets_{};
    std::span<const LayerImage> pluginSceneImages_{};
    const FrameSnapshot* currentSnap_ = nullptr;   ///< dono das pré-composições da composição em curso
    u32 compositionDepth_ = 0;
    u32 prepareDepth_ = 0;                          ///< aninhamento do prepare (guarda de recursão)
    u64 exposureStateBudget_ = 32ull << 20;
    u64 exposureBytesRemaining_ = 0;                ///< one frame budget shared by text, 3D and nested prepares
    u32 nestSalt_ = 0;                              ///< ≠ 0 dentro de uma pré-composição (ids únicos)
    // Exact instance paths, not a truncated hash: duplicated compositions can
    // run at different source times and must not share decoders/GPU uploads.
    std::vector<u64> renderInstancePath_;
    std::map<std::vector<u64>, u32> nestedNamespaces_;
    // O fundo de uma camada de ajuste em OUTRO instante (efeitos de tempo):
    // o próximo `prepare` desenha só as camadas da pilha em [from, limit)
    // (ou só as `only`, escopo 2) sobre fundo transparente se `bare`. Lidos
    // e zerados na entrada do prepare — a filha de uma pré-composição dentro
    // dele não herda o recorte.
    u32 backdropLimit_ = ~0u, backdropFrom_ = 0;
    std::vector<LayerId> backdropOnly_;
    bool backdropBare_ = false;
    u32 backdropBudget_ = 0;   ///< fundos re-renderizados restantes neste quadro (raiz)
    u32 compTargetW_ = 0, compTargetH_ = 0;
    u32 prewarmed_ = 0;
    bool startupPrewarm_ = true;   ///< set_startup_prewarm
    // --- Pré-aquecimento preguiçoso (Fase 8I, §60–62) ------------------------
    // A abertura só compila o que todo projeto usa. Fora do playback, cada
    // quadro preparado varre o projeto (efeitos e 3D de TODAS as camadas, não
    // só as do instante) e junta o que falta; o render compila antes do grafo.
    void scan_for_warmup(const Project& project) noexcept;
    void warm_scene_pipelines(const FrameSnapshot& snapshot) noexcept;
    void flush_warmup() noexcept;
    std::vector<PipelineKey> warmPending_;
    std::vector<EffectTypeId> warmedEffects_;   ///< ordenado; tipos já pedidos
    u32 warmSceneQualities_ = 0;   ///< qualities used by all compositions, including future/nested layers
    u32 warmedSceneSamples_ = 0;  ///< actual GPU sample counts already queued
    u32 warmedForProject_ = 0;
    static constexpr u32 kLowMemoryPrewarmCap = 48;
    void flush_warmup_preview(const RenderSettings& settings) noexcept;
    /// 18/12/2026 (3D que não aparece e playback parado no Moto g54, PowerVR
    /// BXM): a fila inteira (~85 pipelines PBR por contagem de amostras, 2× e 4×
    /// no AUTO) compilava antes do primeiro quadro com o 3D — em compilador
    /// lento, minutos sem quadro novo. Agora, depois de 4 pipelines com média
    /// ≥ kSlowPipelineCompileNs, a prévia compila por no máximo `budgetNs` e
    /// desenha o quadro (o que ele usa compila na hora); o resto fica para os
    /// próximos. Compilador rápido: tudo de uma vez, como antes.
    void flush_warmup_budget(u64 budgetNs) noexcept;
    static constexpr u64 kPreviewPrewarmPausedNs = 1'000'000'000ull;
    static constexpr u64 kPreviewPrewarmPlayingNs = 50'000'000ull;
    /// Média por pipeline acima disso = compilador lento: tocando, nada de
    /// pré-aquecer (só o que o quadro usa).
    static constexpr u64 kSlowPipelineCompileNs = 60'000'000ull;
    u64 warmCompileNs_ = 0;
    u32 warmCompileCount_ = 0;
    bool warmSlowCompiler_ = false;
    u32 framesRendered_ = 0;
    u64 frameNumber_ = 0;
    u64 renderFrameNumber_ = 0;   ///< quadro do backend em render() (buffers extras do Particular)
    // Omega exportação (bug 12): quadro do backend da última varredura de
    // collect_resources (a cada 120 quadros do backend, não "múltiplo de 120").
    u64 lastCollectFrame_ = 0;
    bool lastZeroCopy_ = false;
    u64 videoPlaneUploadBytes_ = 0;
    f32 videoUploadMs_ = 0;
};

} // namespace aurea
