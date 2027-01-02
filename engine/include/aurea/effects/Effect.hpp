// =============================================================================
//  Aurea / effects / Effect.hpp
//
//  A API de efeito do Aurea.
//
//  Um efeito é um objeto SEM ESTADO (um por tipo, no registro). O estado de
//  cada instância — os valores dos parâmetros — mora na layer. A cada frame, o
//  EffectGraph resolve os valores no instante (`EffectEval`) e pergunta ao
//  efeito uma de duas coisas:
//
//   - efeito POR PIXEL: "qual é a tua operação de cor?" (`color_op`). O
//     EffectGraph junta as operações consecutivas num único passe
//     (`color_stack.frag`). O efeito não escreve passe nenhum.
//
//   - qualquer outro: "monte os teus passes" (`build`). O efeito declara
//     texturas e passes no FrameGraph pelo `EffectBuildContext`; o grafo decide
//     ordem, memória e barreiras.
//
//  O efeito NÃO sabe se o frame é preview ou export, nem em que resolução está:
//  ele recebe `texelScale` (texels por pixel da layer) e converte o que é
//  comprimento em pixel. Preview em 1/4 e export em 4K saem do mesmo código.
// =============================================================================
#pragma once

#include "aurea/core/Math.hpp"
#include "aurea/effects/Parameter.hpp"
#include "aurea/memory/Arena.hpp"
#include "aurea/render/FrameGraph.hpp"
#include "aurea/render/ShaderLibrary.hpp"

#include <span>
#include <memory>
#include <limits>
#include <cmath>

#include <initializer_list>
#include <utility>
#include <vector>

namespace aurea::vector { struct DrawProgress; }
namespace aurea::plugins { struct AudioProgram; }

namespace aurea {

enum class EffectClass : u8 {
    /// Função do pixel: `out = f(in)`. Funde com os vizinhos da mesma classe.
    PerPixel = 0,
    /// Precisa da vizinhança (blur, glow, sharpen). Pode expandir a região.
    Neighborhood,
    /// Muda a geometria/domínio (Motion Tile, Transform). Quebra a fusão.
    Domain,
    /// Precisa de outro instante no tempo (eco, trail). Recurso persistente.
    Temporal,
    /// Precisa do frame inteiro (histograma, auto-levels). Compute dedicado.
    Global,
};

struct EffectInfo {
    const char* key = "";        ///< chave estável: "aurea.blur.gaussian"
    const char* name = "";       ///< nome exibido
    const char* category = "";
    EffectClass cls = EffectClass::PerPixel;
};

/// Opcodes do `color_stack.frag`. Os números são contrato com o shader.
enum class ColorOpCode : u32 {
    None = 0,
    Exposure = 1,
    BrightnessContrast = 2,
    Saturation = 3,
    Tint = 4,
    ColorMatrix = 5,
    Levels = 6,
    Curves = 7,
    LumaKey = 8,     ///< mexe no alfa (Chave de luma)
    ChromaKey = 9,   ///< mexe no alfa e tira o derramamento (Chave de croma)
    Invert = 10,     ///< negativo do valor codificado (Inverter)
    Fill = 11,       ///< tinge a camada com uma cor chapada (Preencher)
    BalanceHls = 12, ///< matiz/luz/saturação no HSL (Equilíbrio de cor)
};

/// Uma operação de cor: 16 floats (4 vec4 no shader). `p[0]` é reservado para
/// o opcode; os demais são do efeito.
struct ColorOp {
    ColorOpCode code = ColorOpCode::None;
    f32 p[16]{};
    /// LUT 256x1 (só `Curves`), resolvida no planejamento. É um handle, não um
    /// ponteiro para a curva: a montagem dos passes roda sem o lock do modelo.
    TextureHandle lut{};
};

/// A referência `ref` aponta para a camada `id`? Dentro de uma pré-composição o
/// renderer troca a parte alta do índice pelo sal (0x40000000 | sal << 16 |
/// índice & 0xFFFF); a geração fica.
[[nodiscard]] inline bool same_layer_reference(u64 ref, LayerId id) noexcept {
    if (!ref) return false;
    const LayerId want = LayerId::unpack(ref);
    return want == id || ((id.index & 0x40000000u) && want.generation == id.generation
                          && (want.index & 0xFFFFu) == (id.index & 0xFFFFu));
}

/// Onde a layer cai na composição. Efeitos de domínio usam isto para saber
/// quanto do plano da layer aparece no quadro (Motion Tile cobre a composição
/// depois da escala e da rotação da layer).
/// 1.2.0 (F1): um instante do obturador das Partículas 3D no modo Subquadros:
/// o deslocamento (quadros da composição a partir do quadro) e o espaço 3D da
/// camada e a câmera NAQUELE instante (camada, pais e câmera reais, não
/// extrapolados). Só os campos de matriz valem com `particleSpace`.
struct ParticleShutterSample {
    f64 offset = 0.0;
    Mat4 worldFromLayer = Mat4::identity();
    Mat4 compFromWorld = Mat4::identity();
    Vec3 camRight{1.0f, 0.0f, 0.0f};
    Vec3 camUp{0.0f, 1.0f, 0.0f};
};

struct LayerPlacement {
    Mat4 compFromLayer = Mat4::identity();   ///< px da layer → px da composição
    u32  compWidth = 0;
    u32  compHeight = 0;
    u32  layerWidth = 0;    ///< tamanho natural da layer (resolução cheia)
    u32  layerHeight = 0;
    /// Original layer/path pixels -> this frame's raster source. Vector
    /// bounds, animated shape sizes and glyph padding can move that origin.
    Vec2 sourceShift{};
    /// Copiar fundo: o plano dos efeitos é a caixa da camada com margem, não a
    /// caixa natural. Os pontos relativos (centro...) são gravados na caixa da
    /// camada; `valor * relativeScale + relativeBias` os leva a este plano.
    Vec2 relativeScale{1.0f, 1.0f};
    Vec2 relativeBias{0.0f, 0.0f};
    /// A camada é desenhada DENTRO da cena 3D (um plano no mundo), não na
    /// composição. Aí a matriz `compFromLayer` não diz onde ela aparece: o
    /// corte pela área visível da composição não vale, e usá-lo encolhia a
    /// região que o efeito devolve — o brilho (que depende dela) saía 1x1 e a
    /// camada 3D sumia.
    bool inScene3d = false;
    /// A camada é um PLANO do grupo 3D (desenhada pela cena, com profundidade).
    /// O 3D Shatter devolve a camada intacta e o grupo desenha as peças.
    bool scenePlane = false;
    /// A later tiling stage can read any part of this image, including pixels
    /// outside the final viewport. Earlier effects must retain their bounds.
    bool preserveFullExtent = false;
    /// Lens flare is generated in camera pixels at the projected light origin.
    bool sceneFlare = false;
    Vec2 flarePosition{};
    /// Z (invertido) a partir do qual um ponto da cena está NA FRENTE da fonte
    /// do flare: a fonte com 2 % de folga na direção da câmera, para um plano
    /// na mesma altura dela não a esconder.
    f32 flareDepth = 0.0f;
    /// Camada do Particular (ParticleEmitter::Particular): a folha é desenhada
    /// SEM a rotação da camada e as partículas vivem no espaço 3D dela.
    /// `worldFromLayer` leva px da camada (z para longe) ao mundo, com a
    /// rotação X/Y/Z, a orientação, a posição Z e os pais; `compFromWorld` é a
    /// câmera da composição (a ativa, ou a padrão de 40°) até px da composição
    /// (homogêneo); `camRight`/`camUp` são os eixos da câmera no mundo — os
    /// sprites ficam de frente para ela.
    bool particleSpace = false;
    Mat4 worldFromLayer = Mat4::identity();
    Mat4 compFromWorld = Mat4::identity();
    Mat4 previousParticleProjection = Mat4::identity(); ///< layer -> camera pixels one frame earlier
    /// Camera pixels -> the layer's original raster plane. Keep this separate
    /// from compFromLayer: planning appends downstream effect transforms there,
    /// which a generated emitter must not undo. A dedicated particle sheet uses identity.
    Mat4 particleLayerFromComp = Mat4::identity();
    Vec3 camRight{1.0f, 0.0f, 0.0f};
    Vec3 camUp{0.0f, 1.0f, 0.0f};
    /// Obturador (graus) do desfoque de movimento da camada: > 0 só com a
    /// chave da camada e o desfoque da composição ligados. O Particular usa
    /// para o rastro por partícula (a folha em si não se move).
    f32 shutterAngle = 0.0f;
    f32 shutterPhase = 0.0f;
    /// 1.2.0 (F1): os instantes do obturador das Partículas 3D em Subquadros
    /// (o renderer escolhe quantos, como nas formas). Nulo ou um só = sem
    /// desfoque por subquadro neste quadro.
    std::shared_ptr<const std::vector<ParticleShutterSample>> particleShutter;
    /// Câmera ATIVA da composição (camada de câmera, ou a da composição-mãe
    /// que passa por esta): `cameraView` = vista ← mundo (x direita, y baixo,
    /// z frente) e o campo de visão vertical. Efeitos de ambiente 3D (Aurora)
    /// orientam o céu por ela; falso = sem câmera (a câmera padrão, parada).
    bool cameraActive = false;
    Mat4 cameraView = Mat4::identity();
    f32 cameraFovY = 0.0f;   ///< radianos
    /// 0.3.1 (plugins "shader3d"): a câmera da cena SEMPRE — a ativa ou a
    /// padrão — com `sceneCompFromWorld` = px da composição (homogêneo) ← mundo,
    /// a posição e o plano próximo. `sceneCameraValid` falso = não preenchida
    /// (os efeitos que precisam caem na câmera padrão da composição).
    bool sceneCameraValid = false;
    Mat4 sceneView = Mat4::identity();
    Mat4 sceneCompFromWorld = Mat4::identity();
    Vec3 sceneCameraPosition{};
    /// 0.4.1 (Reflective Floor): o mundo da camada 3D (px da camada → mundo, com
    /// os pais e a rotação), para efeitos que tratam a camada como um plano no
    /// espaço 3D. `layerWorldValid` falso = camada 2D.
    bool layerWorldValid = false;
    Mat4 layerWorld = Mat4::identity();
    f32 sceneFovY = 0.0f;    ///< radianos
    f32 sceneNearZ = 1.0f;
    /// Crop bounds in nominal composition pixels, expanded to cover the 2D
    /// shutter samples. A zero rectangle uses the regular composition bounds.
    Rect exposureViewport{};
};

/// O mundo de uma camada referenciada por um parâmetro (câmera, nulo, luz),
/// no instante do planejamento (EffectResources::layer_world).
struct LayerWorldInfo {
    bool valid = false;
    u16 kind = 0;              ///< LayerKind
    bool threeD = false;
    Mat4 worldFromLayer = Mat4::identity();
    Vec3 position{};           ///< o ponto de âncora no mundo
    f32 fovY = 0.0f;           ///< câmera: campo de visão vertical (radianos)
};

/// Retângulo, em pixels da layer, que o quadro inteiro da composição cobre
/// (caixa da inversa dos quatro cantos). Vazio se a matriz é degenerada.
[[nodiscard]] Rect visible_layer_rect(const LayerPlacement& placement) noexcept;

/// Um valor de preset: parâmetro (índice da declaração) e valor parado
/// (bool = 0/1, enum = índice). `component` escolhe o componente de ponto e
/// cor (0 = x/r ... 3 = w/a); os escalares usam só o 0.
struct EffectPresetValue {
    u32 param;
    f32 value;
    u32 component = 0;
};
/// Preset de um efeito (Effect::presets). `id` é estável — a interface traduz
/// o nome por ele; `name` é o texto do motor (pt-BR).
struct EffectPreset {
    const char* id;
    const char* name;
    std::span<const EffectPresetValue> values;
};

/// Número máximo de amostras de tempo simultâneas no grafo de efeitos.
inline constexpr u32 kMaxTemporalNeighbors = 6;
inline constexpr i32 kMaxTemporalNeighborOffset = 400;

/// A FONTE da camada noutros quadros (Aprimorar: redução de ruído temporal),
/// na mesma região e densidade da entrada. Como `LayerImage::history`, só a
/// imagem que sai da fonte traz isto; o EffectGraph leva cada vizinho pelas
/// etapas anteriores ao efeito que pede (`Effect::wants_neighbors`) e entrega
/// pelo contexto (`EffectBuildContext::neighbors`). `offset` em quadros da
/// fonte (nunca 0); textura inválida = o vizinho não chegou.
struct TemporalNeighbors {
    FGTexture texture[kMaxTemporalNeighbors]{};
    i16 offset[kMaxTemporalNeighbors]{};
    u8 count = 0;
};

/// Uma imagem no plano da layer: a textura e o retângulo (px da layer, em
/// resolução cheia) que ela cobre. Com efeito que expande (blur sem repetir
/// borda, Motion Tile), a região passa da caixa da layer.
struct LayerImage {
    FGTexture texture{};
    Rect      region{};
    u32       width = 0;    ///< texels
    u32       height = 0;
    /// A FONTE da camada num instante anterior (Detectar movimento), na mesma
    /// região e densidade da entrada. Só a imagem que sai da fonte traz isto;
    /// o EffectGraph passa pelas etapas anteriores ao efeito que pede e a
    /// entrega pelo contexto (`EffectBuildContext::history`).
    FGTexture history{};
    /// Vizinhos no tempo da FONTE (Aprimorar), na mesma região e densidade.
    TemporalNeighbors neighbors{};
    /// A cropped source's original transparent canvas. Motion Tile keeps this
    /// domain for its period instead of treating the occupied crop as a tile.
    Rect virtualSourceRegion{};
    /// A PAREDE do Motion Tile: a imagem continua além da caixa da camada (o
    /// EffectGraph leva a marca adiante enquanto a região passar da caixa).
    /// Efeitos que mapeiam a caixa (Corner Pin) estendem o mapa à parede em
    /// vez de recortá-la.
    bool tiled = false;

    [[nodiscard]] bool valid() const noexcept { return texture.valid() && width && height; }
    /// Texels por pixel de layer.
    [[nodiscard]] f32 texel_scale_x() const noexcept { return region.w > 0 ? width / region.w : 1.0f; }
    [[nodiscard]] f32 texel_scale_y() const noexcept { return region.h > 0 ? height / region.h : 1.0f; }
};

class Effect;
struct Layer;

/// Um passo de um efeito-PILHA (plugin do tipo "stack"): um efeito embutido e
/// os valores parados que ele recebe NESTE instante. Os parâmetros que não
/// aparecem em `values` ficam no padrão da declaração do embutido.
struct StackStep {
    EffectTypeId type = 0;
    std::vector<std::pair<u32, ParamValue>> values;   ///< (índice do parâmetro, valor)
};

/// De qual camada o Espectro de áudio lê o som (ver `EffectResources::audio_spectrum`).
enum class AudioSpectrumSource : u8 {
    /// A própria camada se ela tem som; senão a camada com som mais próxima
    /// ABAIXO dela na pilha; senão a primeira da composição que tem som.
    Automatic = 0,
    /// Só a própria camada (um vídeo com trilha). Sem som, o espectro repousa.
    ThisLayer,
    /// A primeira camada com som da composição (a de baixo).
    FirstWithAudio,
};

/// O que o Espectro de áudio pede ao renderer no planejamento.
struct AudioSpectrumRequest {
    const Layer* host = nullptr;       ///< a camada dona do efeito (só no planejamento)
    AudioSpectrumSource source = AudioSpectrumSource::Automatic;
    u32 bands = 32;                    ///< 1..kAudioSpectrumMaxBands
    f32 gain = 1.0f;                   ///< sensibilidade (1 = 0 dB)
};

/// Teto de faixas de um espectro (uma textura `bands`×1).
inline constexpr u32 kAudioSpectrumMaxBands = 128;

/// O que o Mapa de profundidade (IA) pede ao renderer no planejamento.
struct DepthMapRequest {
    /// A camada dona (só no planejamento). Nula = a prévia do catálogo, que
    /// usa a foto das prévias recortada como a cartela.
    const Layer* host = nullptr;
    const EffectInstance* instance = nullptr; ///< a instância (estado da suavização)
    FrameIndex localTime{0};
    /// Suavização no tempo dos limites (percentis 2º/98º): 0 = cada quadro com
    /// os seus; perto de 1 = os limites andam devagar e o mapa não "respira".
    f32 smoothing = 0.7f;
    bool foreground = false;
    /// Separa o estado da suavização de quem pede o mapa de OUTRA camada
    /// (a camada de ajuste lê o da foto/vídeo abaixo dela).
    u64 stateSalt = 0;
    /// Rotobrush com traços — Refinar borda (ai::RotoRefine): raio em px da
    /// FONTE (0 = o recorte da grade, como antes) e a cor do objeto na borda.
    /// `smoothing` leva o "Reduzir trepidação".
    f32 rotoEdgeRadius = 0.0f;
    bool rotoDecontaminate = false;
    f32 rotoMotionBlur = 0.0f;
    /// "Remover fundo" (ai::BgRemoveService): o recorte por quadro do cache
    /// em vez do mapa cru. `bgModel` = ai::kBgModel* pedido pelo efeito.
    bool backgroundRemove = false;
    u32 bgModel = 0;
    /// Luz de cena pode renderizar com luz espacial antes de ter um mapa.
    bool allowSpatialFallback = false;
};

/// A disparidade 256×256 da FONTE da camada (R: normalizada pelos percentis
/// do próprio quadro, maior = mais perto) e os limites suavizados no MESMO
/// espaço: o shader prende em [lo, hi].
struct DepthMapResult {
    TextureHandle texture{};
    f32 lo = 0.0f;
    f32 hi = 1.0f;
    bool failed = false;
    i64 sourceTimeUs = -1; ///< foreground preview must pair this source frame with its mask
    /// O mapa é de OUTRA camada (camada de ajuste): px de quem pede → px da
    /// fonte do mapa, por linha (x, y, deslocamento) e o tamanho natural dela
    /// em `w`. Zero = o mapa cobre a caixa natural de quem pede.
    Vec4 mapX{};
    Vec4 mapY{};
    /// Rotobrush: 0 = a grade (R16F kSize²); 1 = alfa refinado (R8, resolução
    /// do quadro); 2 = RGBA8 refinado (cor do objeto na borda + alfa).
    u8 rotoRefined = 0;
};

/// O que a Forma de onda e o Espectro de áudio pedem ao renderer: o som de
/// UMA camada (com os efeitos de áudio dela) numa janela em volta do quadro.
struct AudioAnalysisRequest {
    const Layer* host = nullptr;          ///< a camada dona (só no planejamento)
    const EffectInstance* instance = nullptr;
    u64 layer = 0;                        ///< a camada escolhida (LayerId empacotado); 0 = a própria
    bool spectrum = false;                ///< false = forma de onda
    u32 count = 0;                        ///< amostras exibidas / faixas
    f32 durationMs = 200.0f;
    f32 offsetMs = 0.0f;
    u32 channel = 0;                      ///< forma de onda: 0 mono, 1 esquerdo, 2 direito
    f32 startHz = 20.0f, endHz = 1000.0f; ///< espectro
    bool averaging = false;               ///< espectro: média de janelas ao longo da duração
};

/// Textura `count`×1 (forma de onda: R = amostra com sinal; espectro: R =
/// magnitude linear) e a faixa mais forte (0..1 do caminho).
struct AudioAnalysisResult {
    TextureHandle texture{};
    f32 peak = 0.0f;
};

/// 0.4.6: texturas persistentes que um efeito pode resolver no planejamento
/// (as imagens do pacote de um plugin) e ler na montagem (EffectEval::auxImages).
inline constexpr u32 kEffectAuxImages = 8;

/// Recursos persistentes de efeito (LUTs de curva). Implementado pelo renderer.
struct EffectMotionState;
class EffectResources {
public:
    /// 0 uses the saved parameter. 1–3 are temporary cutout views.
    [[nodiscard]] virtual u32 cutout_view(const Layer*, const EffectInstance*) const noexcept { return 0; }
    virtual ~EffectResources() = default;
    /// Frames since the latest detected beat, or infinity when there is none.
    [[nodiscard]] virtual f64 frames_since_beat(f64) const noexcept {
        return std::numeric_limits<f64>::infinity();
    }
    /// 0.4.6: imagem RGBA8 `width`×`height` (as "textures" de um plugin),
    /// guardada por `key`; `srgb` = a GPU lineariza ao amostrar. Sobe uma vez
    /// e fica enquanto for usada. Nula = sem GPU (o shader lê preto).
    [[nodiscard]] virtual TextureHandle image_texture(u64 key, const u8* rgba, u32 width, u32 height, bool srgb) noexcept {
        (void)key; (void)rgba; (void)width; (void)height; (void)srgb;
        return {};
    }
    // Equal-distance positions (xy) and tangent (z, radians), in host-layer pixels.
    [[nodiscard]] virtual std::vector<Vec4> repeat_path(const Layer*, u32, f32, u64 guide = 0) noexcept { (void)guide; return {}; }
    /// 0.3.1: o mundo da camada `ref` (câmera, nulo, luz...) da composição de
    /// `host` no instante `compTime` (quadros da composição). Falso = não existe,
    /// oculta ou fora do tempo.
    [[nodiscard]] virtual bool layer_world(const Layer* host, u64 ref, f64 compTime, LayerWorldInfo& out) noexcept {
        (void)host; (void)ref; (void)compTime; out = LayerWorldInfo{};
        return false;
    }
    /// Rig 2D v2 (aurea.rig.part): os valores, no instante `compTime` (quadros
    /// da composição de `host`), do primeiro efeito `type` ligado da camada `ref`
    /// da mesma composição — o "Controle do rig" das partes. Devolve quantos
    /// valores escreveu em `out` (0 = sem camada ou sem o efeito).
    [[nodiscard]] virtual u32 layer_effect_values(const Layer* host, u64 ref, u32 type, f64 compTime, ParamValue* out,
                                                  u32 capacity) noexcept {
        (void)host; (void)ref; (void)type; (void)compTime; (void)out; (void)capacity;
        return 0;
    }
    /// Física ao vivo do cabelo (face_rig::HairLive): o que soma aos elos das
    /// partes do Controle `ref` enquanto a pessoa mexe. Só a prévia responde; o
    /// export nunca vê. `pull` = quanto a mão puxa, 0..1.
    [[nodiscard]] virtual bool live_hair(u64 ref, Vec2* links, u32 count, f32& pull) noexcept {
        (void)ref; (void)links; (void)count; (void)pull;
        return false;
    }
    /// Fantoche (balanço): composição ← camada `host` em 2D, com os pais, no
    /// instante `compTime` (quadros da composição do planejamento). Falso =
    /// indisponível (o balanço não herda o movimento da camada).
    [[nodiscard]] virtual bool host_world_2d(const Layer* host, f64 compTime, Mat4& out) noexcept {
        (void)host; (void)compTime; out = Mat4::identity();
        return false;
    }
    /// LUT 256x1 da curva, criada/atualizada só quando a curva muda.
    virtual void temporal_failure(Status) noexcept {}
    /// Reports a failed effect while the preview retains its input fallback.
    virtual void effect_failure(Status failure) noexcept { temporal_failure(failure); }
    [[nodiscard]] virtual bool motion_state(const Layer*, u64, f64, bool, EffectMotionState&) noexcept { return false; }
    [[nodiscard]] virtual TextureHandle curve_lut(const CurveData& curve) noexcept = 0;
    [[nodiscard]] virtual TextureHandle cube_lut(AssetId) noexcept { return {}; }
    /// Textura RGBA32F `width`×`height` de DADO (lida por texelFetch no vértice:
    /// a grade tesselada da Malha de deformação), guardada por `key` como as LUTs.
    [[nodiscard]] virtual TextureHandle data_texture(u64 key, const Vec4* texels, u32 width, u32 height) noexcept {
        (void)key; (void)texels; (void)width; (void)height;
        return {};
    }
    /// Data assembled during effect graph construction, available to the same frame.
    [[nodiscard]] virtual TextureHandle upload_effect_data(u64, const Vec4*, u32, u32) noexcept { return {}; }
    /// Fração das amostras que os efeitos caros usam neste quadro (0,25..1).
    /// Preview adaptativo/calor < 1; export e prévia do catálogo = 1 sempre.
    [[nodiscard]] virtual f32 effect_quality() const noexcept { return 1.0f; }
    /// Motion analysis density for adaptive preview. Final-quality renderers
    /// expose 1, independently of the device's current preview decision.
    [[nodiscard]] virtual f32 motion_analysis_scale() const noexcept { return 1.0f; }
    /// This frame is one of a playing preview: an effect with a lighter path
    /// uses it. The paused preview and the export always get the final picture.
    [[nodiscard]] virtual bool playback_frame() const noexcept { return false; }
    /// Espectro do som que uma camada toca NESTE quadro: textura `bands`×1
    /// (R = magnitude 0..1 da faixa, dos graves aos agudos; G = nível geral
    /// do quadro). Calculado do áudio decodificado, sem estado entre quadros:
    /// o mesmo quadro dá a mesma textura no preview, no scrubbing e no export.
    /// Nula = sem som, sem decoder ou sem GPU (o efeito desenha o repouso).
    [[nodiscard]] virtual TextureHandle audio_spectrum(const AudioSpectrumRequest& request) noexcept {
        (void)request;
        return TextureHandle{};
    }
    /// Mapa de profundidade da fonte da camada neste quadro (ai/DepthMapService:
    /// um cálculo por quadro-fonte, o mesmo no preview e no export). Textura
    /// nula = camada sem foto/vídeo, rede indisponível ou, no preview de um
    /// vídeo, ainda calculando — o efeito devolve a entrada.
    [[nodiscard]] virtual DepthMapResult depth_map(const DepthMapRequest& request) noexcept {
        (void)request;
        return DepthMapResult{};
    }
    /// O som da camada escolhida no quadro do planejamento, analisado (ver
    /// `AudioAnalysisRequest`). Textura nula = sem som / sem GPU: o efeito
    /// desenha o repouso (linha reta).
    [[nodiscard]] virtual AudioAnalysisResult audio_analysis(const AudioAnalysisRequest& request) noexcept {
        (void)request;
        return AudioAnalysisResult{};
    }
};

/// Valores resolvidos de UMA instância num instante.
///
/// `instance` e `resources` só valem durante o PLANEJAMENTO (sob o lock do
/// modelo). Na montagem dos passes o efeito lê apenas `values`, que são cópias.
enum class TemporalCoordinates : u8 { Image, Composition };
struct EffectTemporalSample {
    f64 time = 0.0;
    u32 snapshot = kInvalidIndex;
    // Maps checkout-image pixels (ordinary sources) or composition pixels
    // (a compositor-integrated source) into original layer coordinates.
    Mat4 layerFromCoordinates = Mat4::identity();
    TemporalCoordinates coordinates = TemporalCoordinates::Image;
};
[[nodiscard]] inline Mat4 temporal_sample_matrix(const EffectTemporalSample& sample,
                                                const Mat4& compFromImage, Vec2 sourceShift) noexcept {
    Mat4 matrix = Mat4::translation(Vec3{sourceShift.x,sourceShift.y,0}) * sample.layerFromCoordinates;
    if (sample.coordinates == TemporalCoordinates::Composition) matrix = matrix * compFromImage;
    return matrix;
}
struct EffectMotionState {
    Vec3 position{}, anchor{}, rotation{};
    Vec3 scale{1,1,1};
};

namespace plugins { struct SimulationRequest; }

struct EffectEval {
    const Effect*         effect = nullptr;
    const EffectInstance* instance = nullptr;
    EffectResources*      resources = nullptr;
    const ParamValue*     values = nullptr;
    u32                   valueOffset = 0;     ///< posição em EffectPlan::values
    u32                   count = 0;
    u32                   effectIndex = 0;     ///< posição na layer (painel)
    FrameIndex            localTime{0};
    f64                   framesPerSecond = 30.0;
    f64                   compositionTime = std::numeric_limits<f64>::quiet_NaN();
    /// Progress through the visible clip, independent of source offset/remapping.
    /// Captured while the layer is locked; effects may use it during GPU build.
    f32                   clipProgress = 0.0f;
    /// Texels por pixel de layer na resolução de trabalho. Todo comprimento
    /// em pixel (raio de blur, passo de nitidez) é multiplicado por isto.
    f32                   texelScale = 1.0f;
    const LayerPlacement* placement = nullptr;
    /// A camada dona do efeito. Como `instance`, só vale no PLANEJAMENTO.
    const Layer*          layer = nullptr;
    const Layer*          parameterLayer = nullptr; ///< During planning only.
    std::shared_ptr<const plugins::SimulationRequest> simulation;
    BufferHandle simulationState{};               ///< Exact GPU state prepared before the frame.
    /// Recurso resolvido no planejamento por `Effect::resolve_resources` (o
    /// espectro do som, por exemplo) e que VIAJA até a montagem — como a LUT
    /// da curva no ColorOp. Textura persistente do renderer, fora do grafo.
    TextureHandle         aux{};
    /// Mais recursos persistentes do planejamento, para efeitos que leem
    /// várias tabelas (Correção de cor: curvas RGB, curvas de matiz e a LUT).
    TextureHandle         auxExtra[2]{};
    /// 0.4.6: imagens persistentes resolvidas no planejamento (plugins).
    TextureHandle         auxImages[kEffectAuxImages]{};
    Vec4                  auxInfo{};   ///< o que o efeito quiser anotar junto (nº de faixas...)
    f64                   auxTimeFrames = std::numeric_limits<f64>::quiet_NaN();
    i64                   foregroundSourceTimeUs = -1;
    std::shared_ptr<const std::vector<Vec4>> pathSamples;
    std::shared_ptr<std::vector<EffectTemporalSample>> temporalSamples;
    /// Mapa de profundidade de outra camada (ver DepthMapResult::mapX).
    Vec4 auxMapX{};
    Vec4 auxMapY{};
    f64 fractionalTime = std::numeric_limits<f64>::quiet_NaN();

    [[nodiscard]] f64 time_frames() const noexcept {
        return std::isfinite(fractionalTime) ? fractionalTime : static_cast<f64>(localTime.value);
    }
    [[nodiscard]] const ParamValue& value(u32 i) const noexcept { return values[i]; }
    [[nodiscard]] f32  f(u32 i) const noexcept { return values[i].v[0]; }
    [[nodiscard]] bool b(u32 i) const noexcept { return values[i].as_bool(); }
    [[nodiscard]] u32  e(u32 i) const noexcept { return values[i].as_enum(); }
    [[nodiscard]] Vec2 p2(u32 i) const noexcept { return values[i].as_vec2(); }
    [[nodiscard]] Vec4 color(u32 i) const noexcept { return values[i].as_color(); }
    [[nodiscard]] const CurveData* curve(u32 i) const noexcept {
        const u64 idx = values[i].ref;
        return instance && idx < instance->curves.size() ? &instance->curves[idx] : nullptr;
    }
};

/// Uma textura amarrada a um slot num passe de tela cheia.
struct PassTexture {
    FGTexture     graph{};     ///< textura do grafo (barreira automática)
    TextureHandle raw{};       ///< textura persistente fora do grafo (LUT)
    CommonSampler sampler = CommonSampler::LinearClamp;
};

/// O que o efeito recebe para montar os passes.
struct EffectSceneDepth {
    FGTexture full{};
    FGTexture half{};
    Mat4 worldFromClip = Mat4::identity();
    Vec3 camera{};
};

class EffectBuildContext {
public:
    EffectBuildContext(FrameGraph& graph, ShaderLibrary& shaders, Arena& frameArena,
                       EffectResources& resources, SurfaceFormat workFormat,
                       u32 maxTextureSize, Vec2 rasterPerCompPixel = Vec2{1.0f, 1.0f}) noexcept
        : graph_(graph), shaders_(shaders), arena_(frameArena), resources_(resources),
          workFormat_(workFormat), maxTexture_(maxTextureSize), rasterPerCompPixel_(rasterPerCompPixel) {}

    using TemporalCheckout = bool (*)(void*, u32, LayerImage&, Mat4&, f32&);
    void set_temporal_checkout(void* owner, TemporalCheckout checkout) noexcept {
        temporalOwner_ = owner; temporalCheckout_ = checkout;
    }
    [[nodiscard]] bool temporal_checkout(u32 snapshot, LayerImage& image, Mat4& matrix, f32& opacity) noexcept {
        return temporalCheckout_ && temporalCheckout_(temporalOwner_, snapshot, image, matrix, opacity);
    }
    [[nodiscard]] FrameGraph& graph() noexcept { return graph_; }
    [[nodiscard]] ShaderLibrary& shaders() noexcept { return shaders_; }
    [[nodiscard]] EffectResources& resources() noexcept { return resources_; }
    [[nodiscard]] SurfaceFormat work_format() const noexcept { return workFormat_; }
    [[nodiscard]] u32 max_texture_size() const noexcept { return maxTexture_; }
    [[nodiscard]] Vec2 raster_per_comp_pixel() const noexcept { return rasterPerCompPixel_; }
    [[nodiscard]] f32 max_sampler_anisotropy() const noexcept { return shaders_.max_sampler_anisotropy(); }
    [[nodiscard]] const EffectSceneDepth& scene_depth() const noexcept { return sceneDepth_; }
    void set_scene_depth(const EffectSceneDepth& depth) noexcept { sceneDepth_ = depth; }

    /// Textura de trabalho (formato de trabalho, alvo de render + amostrável).
    [[nodiscard]] FGTexture texture(const char* name, u32 width, u32 height) noexcept;

    /// Passe de tela cheia: um triângulo, o pipeline pedido, até 4 texturas e
    /// um bloco de uniforms (copiado para a arena do frame).
    u32 fullscreen_pass(const char* name, PassStage stage, FGTexture target, ShaderId fragment,
                        std::initializer_list<PassTexture> textures,
                        const void* uniforms, u32 uniformBytes,
                        LoadOp load = LoadOp::DontCare) noexcept;
    /// 0.4.6: o mesmo com até `binding::kTextureSlots` texturas (plugins com
    /// muitas entradas e imagens do pacote). As amarrações vão para a arena do frame.
    u32 fullscreen_pass(const char* name, PassStage stage, FGTexture target, ShaderId fragment,
                        const PassTexture* textures, u32 textureCount,
                        const void* uniforms, u32 uniformBytes,
                        LoadOp load = LoadOp::DontCare, BufferHandle storage = {}) noexcept;

    /// Passe de GEOMETRIA gerada no vértice (sem vertex buffer): `vertexCount`
    /// vértices pelo pipeline (vertex, fragment), cor limpa para transparente
    /// e, com `depth`, teste/escrita de profundidade (Z reverso, textura
    /// transitória do tamanho do alvo). É o das bolas: uma instância por
    /// célula da grade, desenhada como um quadrado que o fragmento arredonda.
    /// Com `blend`, o pipeline mistura pré-multiplicado no alvo (`BlendMode::Add`
    /// = soma; qualquer outro = "sobre"), para geometria que se sobrepõe sem
    /// profundidade (as partículas do Particular).
    u32 geometry_pass(const char* name, PassStage stage, FGTexture target, ShaderId vertex, ShaderId fragment,
                      std::initializer_list<PassTexture> textures, const void* uniforms, u32 uniformBytes,
                      u32 vertexCount, bool depth, bool blend = false,
                      BlendMode blendMode = BlendMode::Normal) noexcept;
    /// O mesmo passe com profundidade, desenhado com até `samples` amostras por
    /// pixel e resolvido em `target` (borda suave de geometria menor que o
    /// pixel). Sem MSAA no aparelho, é o `geometry_pass` comum.
    u32 geometry_pass_smooth(const char* name, PassStage stage, FGTexture target, ShaderId vertex, ShaderId fragment,
                             std::initializer_list<PassTexture> textures, const void* uniforms, u32 uniformBytes,
                             u32 vertexCount, u32 samples) noexcept;

    /// Resolução de uma região em texels na escala pedida, limitada ao máximo
    /// do aparelho (a escala é reduzida uniformemente se passar).
    void region_size(const Rect& region, f32 texelScale, u32& outW, u32& outH) const noexcept;

    /// `uvMap` que leva o uv (0..1) da SAÍDA para o uv da ENTRADA quando as
    /// regiões diferem: uv_in = uv_out * xy + zw.
    [[nodiscard]] static Vec4 uv_map(const Rect& outRegion, const Rect& inRegion) noexcept;

    /// A camada num instante anterior, já pelas etapas que vêm antes do efeito
    /// (só durante o `build` de um efeito com `Effect::wants_history`). Inválida
    /// quando a fonte não tem passado (imagem, texto, forma: parados no tempo).
    [[nodiscard]] const LayerImage& history() const noexcept { return history_; }
    void set_history(const LayerImage& image) noexcept { history_ = image; }

    /// Os vizinhos no tempo (Aprimorar), já pelas etapas que vêm antes do
    /// efeito (só durante o `build` de um efeito com `Effect::wants_neighbors`).
    /// Vazio = a fonte não tem tempo (foto, texto) ou o efeito não pediu.
    struct NeighborImage {
        LayerImage image{};
        i32 offset = 0;   ///< quadros da fonte (−3..3, sem o 0)
    };
    [[nodiscard]] std::span<const NeighborImage> neighbors() const noexcept { return neighbors_; }
    void set_neighbors(std::span<const NeighborImage> images) noexcept { neighbors_ = images; }

    /// Outra camada da composição desenhada como ENTRADA de um efeito (o mapa
    /// do Mapa de deslocamento): a imagem dela no quadro da composição
    /// (região 0,0..largura,altura da composição, em px da composição), com
    /// transform, máscaras e efeitos dela, no MESMO instante. O renderer
    /// desenha as camadas pedidas por `Effect::input_layer_param` antes das
    /// outras e as publica aqui.
    struct LayerInput {
        u64 layer = 0;          ///< LayerId empacotado (com o sal da pré-composição)
        LayerImage image{};
        bool sourceOnly = false;
    };
    void set_layer_inputs(std::span<const LayerInput> inputs) noexcept { layerInputs_ = inputs; }
    /// A camada `layer` (LayerId empacotado, como no parâmetro de referência)
    /// desenhada neste quadro; nula se ela não aparece agora (fora do tempo,
    /// apagada, sem GPU). Dentro de uma pré-composição os ids do renderer
    /// levam o sal dela: a comparação usa índice baixo + geração.
    /// A source-only map uses the media box and ignores placement, effects and opacity.
    [[nodiscard]] const LayerImage* layer_input(u64 layer, bool sourceOnly = false) const noexcept;

    /// A FORMA que o efeito recebe do renderer (alfa da imagem), em px da
    /// composição: a máscara da camada de ajuste ou a silhueta do texto/forma
    /// que virou vidro. Só para quem diz sim em `Effect::consumes_layer_mask`.
    [[nodiscard]] const LayerImage& layer_mask() const noexcept { return layerMask_; }
    void set_layer_mask(const LayerImage& image) noexcept { layerMask_ = image; }

private:
    FrameGraph&      graph_;
    ShaderLibrary&   shaders_;
    Arena&           arena_;
    EffectResources& resources_;
    SurfaceFormat    workFormat_;
    u32              maxTexture_;
    Vec2             rasterPerCompPixel_;
    void* temporalOwner_ = nullptr;
    TemporalCheckout temporalCheckout_ = nullptr;
    LayerImage       history_{};
    LayerImage       layerMask_{};
    std::span<const NeighborImage> neighbors_{};
    std::span<const LayerInput> layerInputs_{};
    EffectSceneDepth sceneDepth_{};
};

// -----------------------------------------------------------------------------
// O efeito
// -----------------------------------------------------------------------------
/// Bytes reservados para os uniforms de `Effect::scene_draw`.
inline constexpr u32 kEffectSceneUniformBytes = 1024;

/// O que um efeito gerador desenha dentro do passe da cena 3D, com a profundidade
/// dos modelos e planos (ver `Effect::scene_draw`).
struct EffectSceneDraw {
    ShaderId vertex = ShaderId::Count;
    ShaderId fragment = ShaderId::Count;
    u32  vertices = 0;
    u32  uniformBytes = 0;
    bool additive = false;
};

class Effect {
public:
    virtual ~Effect() = default;

    [[nodiscard]] virtual const EffectInfo& info() const noexcept = 0;
    [[nodiscard]] EffectTypeId type_id() const noexcept { return effect_type_id(info().key); }
    [[nodiscard]] EffectClass effect_class() const noexcept { return info().cls; }

    virtual void declare_parameters(ParameterRegistry& params) const = 0;

    /// Pipelines que o efeito usa, para o pré-aquecimento.
    virtual void pipelines(std::vector<PipelineKey>& out, SurfaceFormat work) const {
        (void)out; (void)work;
    }

    /// Nos valores atuais, o efeito não muda nada? (blur de raio 0, exposição
    /// 0). Efeito neutro sai da cadeia — nenhum passe.
    [[nodiscard]] virtual bool is_identity(const EffectEval& eval) const noexcept {
        (void)eval;
        return false;
    }

    /// Sampling may move source pixels outside the visible viewport back into
    /// view. Earlier effects must preserve their full output for this reader.
    [[nodiscard]] virtual bool needs_full_input() const noexcept { return false; }
    [[nodiscard]] virtual SceneDepthResolution scene_depth_resolution() const noexcept { return SceneDepthResolution::None; }
    /// O pedido nos valores deste quadro (um efeito pode dispensar a profundidade pela opção).
    [[nodiscard]] virtual SceneDepthResolution scene_depth_for(const EffectEval&) const noexcept { return scene_depth_resolution(); }
    [[nodiscard]] virtual std::shared_ptr<const plugins::AudioProgram> audio_program() const noexcept { return {}; }

    /// VALORES DE DEMONSTRAÇÃO — os que a PRÉVIA do catálogo usa (Fase 7.3
    /// §13). O vetor chega preenchido com os padrões da declaração; o efeito
    /// sobrescreve o que precisar para que a prévia MOSTRE o que ele faz.
    ///
    /// Isto existe porque o padrão de fábrica de quase todo efeito é neutro
    /// (desfoque 0, nitidez 0, brilho 0): a prévia de um efeito desligado não
    /// diz nada a ninguém. A instância vem junto porque curvas e degradês
    /// vivem nela, não no valor. Devolver `false` mantém os padrões.
    [[nodiscard]] virtual bool demo_values(EffectInstance& instance,
                                           std::vector<ParamValue>& values) const noexcept {
        (void)instance; (void)values;
        return false;
    }

    /// Presets do efeito (o do app antigo: Impacto/Na mão/Glitch do Tremor
    /// em trancos). Cada um escreve os valores parados dos parâmetros que
    /// lista (Engine::apply_effect_preset, um passo de desfazer); a interface
    /// mostra uma fileira de fichas no topo do cartão. Vazio = sem fileira.
    [[nodiscard]] virtual std::span<const EffectPreset> presets() const noexcept { return {}; }

    /// Só efeitos por pixel: a operação que entra no passe de cor fundido.
    [[nodiscard]] virtual bool color_op(const EffectEval& eval, ColorOp& out) const noexcept {
        (void)eval; (void)out;
        return false;
    }

    /// Recursos que só existem sob o lock do modelo (o espectro do som da
    /// camada, por exemplo) são resolvidos AQUI, no planejamento, e guardados
    /// em `eval.aux`/`eval.auxInfo` para a montagem. `eval.resources` pode
    /// ser nulo (teste sem GPU): aí o efeito monta sem o recurso.
    virtual void resolve_resources(EffectEval& eval) const noexcept { (void)eval; }
    virtual void plan_simulation(EffectEval&) const noexcept {}

    /// O efeito compara a camada com ela mesma num instante ANTERIOR (Detectar
    /// movimento): o renderer decodifica a fonte nesse instante e o EffectGraph
    /// a leva pelas etapas anteriores até ele (`EffectBuildContext::history`).
    [[nodiscard]] virtual bool wants_history() const noexcept { return false; }
    /// Optional temporal source request, evaluated while the layer is locked.
    /// Zero uses the current source. Existing temporal effects retain their
    /// renderer contracts; new effects can request a deterministic past frame.
    [[nodiscard]] virtual f64 history_delay_frames(const EffectEval& eval) const noexcept { (void)eval; return 0.0; }

    /// O efeito lê VIZINHOS no tempo da fonte (Aprimorar: redução de ruído
    /// temporal compensada por movimento). O EffectGraph leva os vizinhos que
    /// o renderer trouxe pelas etapas anteriores até ele.
    [[nodiscard]] virtual bool wants_neighbors() const noexcept { return false; }
    /// Quais vizinhos, nos valores atuais (avaliado sob o lock do modelo):
    /// escreve até `kMaxTemporalNeighbors` deslocamentos em quadros da FONTE
    /// (até ±kMaxTemporalNeighborOffset, por ordem de prioridade) e devolve quantos.
    [[nodiscard]] virtual u32 temporal_neighbors(const EffectEval& eval, i32* offsets) const noexcept {
        (void)eval; (void)offsets;
        return 0;
    }
    /// false: the playing preview does not fetch the neighbours (the effect's
    /// lighter path works without them).
    [[nodiscard]] virtual bool neighbors_in_playback() const noexcept { return true; }

    /// Índice do parâmetro (referência a camada) cuja camada o efeito LÊ como
    /// imagem (Mapa de deslocamento); −1 = nenhum. O renderer inclui essa
    /// camada no quadro mesmo com o olho desligado, desenha-a na composição
    /// e a entrega por `EffectBuildContext::layer_input`.
    [[nodiscard]] virtual i32 input_layer_param() const noexcept { return -1; }
    /// Multi-input effects retain the legacy single-map contract by default.
    [[nodiscard]] virtual u32 input_layer_count() const noexcept { return input_layer_param() >= 0 ? 1u : 0u; }
    [[nodiscard]] virtual i32 input_layer_param_at(u32 slot) const noexcept { return slot == 0 ? input_layer_param() : -1; }
    [[nodiscard]] virtual bool input_layer_uses_source(u32) const noexcept { return false; }
    /// Apontar para a PRÓPRIA camada = parâmetro vazio, e vazio = a imagem que
    /// chega ao efeito. O renderer não desenha a camada de novo como entrada.
    [[nodiscard]] virtual bool own_layer_reads_input() const noexcept { return false; }

    /// Margem (px da layer) que o efeito lê em volta de cada pixel. É o que o
    /// EffectGraph soma para recortar a região visível de um efeito anterior
    /// sem cortar o que este precisa.
    [[nodiscard]] virtual f32 input_margin(const EffectEval& eval) const noexcept {
        (void)eval;
        return 0.0f;
    }

    /// Monta os passes. `input` é a imagem de entrada; a saída vai em `out`.
    /// `margin` é quanto da vizinhança além do quadro visível os efeitos
    /// seguintes vão ler (px da layer).
    [[nodiscard]] virtual Status build(EffectBuildContext& ctx, const EffectEval& eval,
                                       const LayerImage& input, f32 margin,
                                       LayerImage& out) const {
        (void)ctx; (void)eval; (void)input; (void)margin; (void)out;
        return Status{Errc::NotImplemented, "efeito sem passe"};
    }

    /// Efeito que é uma PILHA de efeitos embutidos (plugin de pilha). No
    /// PLANEJAMENTO o EffectGraph troca a instância pelos passos que isto
    /// devolve, com os valores já resolvidos no instante (keyframes e
    /// expressões do usuário incluídos). Cada embutido entra no plano como se a
    /// pessoa o tivesse posto ali: fusão de cor, identidade, recursos
    /// (`resolve_resources`), margens e a dobra do Transform final valem igual.
    /// Falso = efeito comum (o padrão). `expands_stack` é a pergunta barata
    /// que o planejamento faz antes (só o plugin de pilha diz sim).
    [[nodiscard]] virtual bool expands_stack() const noexcept { return false; }

    /// O efeito pode ser desenhado direto na cena 3D, em vez de numa folha 2D?
    [[nodiscard]] virtual bool scene_capable(const EffectEval& eval) const noexcept { (void)eval; return false; }
    /// Preenche `uniforms` (até kEffectSceneUniformBytes) e `out` para o passe da
    /// cena; `clip` é mundo → clip da câmera da cena. Falso = nada a desenhar.
    [[nodiscard]] virtual bool scene_draw(const EffectEval& eval, const Mat4& clip, f32 opacity,
                                          void* uniforms, EffectSceneDraw& out) const noexcept {
        (void)eval; (void)clip; (void)opacity; (void)uniforms; (void)out;
        return false;
    }
    [[nodiscard]] virtual bool expand_stack(const ParamValue* values, u32 count,
                                            std::vector<StackStep>& out) const {
        (void)values; (void)count; (void)out;
        return false;
    }

    /// Transform: quando é o ÚLTIMO efeito da layer, ele não precisa de passe —
    /// entra na matriz da composição. Devolve true e ajusta matriz/opacidade.
    [[nodiscard]] virtual bool fold_into_composite(const EffectEval& eval, Mat4& layerMatrix,
                                                   f32& opacity) const noexcept {
        (void)eval; (void)layerMatrix; (void)opacity;
        return false;
    }

    /// Efeito que age na GEOMETRIA da camada vetorial, antes de ela virar
    /// pixel (Progresso do desenho). O renderer só avalia os valores de quem
    /// diz sim aqui — a pergunta é barata, a avaliação não.
    [[nodiscard]] virtual bool edits_vector_geometry() const noexcept { return false; }
    /// O corte dos contornos da camada vetorial no instante: o renderer chama
    /// ao montar a malha (sob o lock do modelo; `eval.layer` é a camada) e
    /// desenha só o que `out` disser. Devolve true se escreveu. A cadeia de
    /// pixels segue o contrato de sempre: o efeito diz em `is_identity` se,
    /// numa camada vetorial, ainda tem passe a montar.
    [[nodiscard]] virtual bool vector_progress(const EffectEval& eval, vector::DrawProgress& out) const noexcept {
        (void)eval; (void)out;
        return false;
    }

    /// O efeito usa a máscara da camada de ajuste como FORMA (Liquid Glass) em
    /// vez de ser recortado por ela: o renderer a entrega em
    /// `EffectBuildContext::layer_mask`.
    [[nodiscard]] virtual bool consumes_layer_mask(const EffectEval& eval) const noexcept {
        (void)eval;
        return false;
    }
};

} // namespace aurea
