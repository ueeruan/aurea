// =============================================================================
//  Aurea / timeline / Layer.hpp
//
//  A camada. Uma só struct para todos os tipos — vídeo, texto, shape, null,
//  câmera, luz, modelo 3D, partículas, composição aninhada.
//
//  Por que não herança: a timeline precisa ordenar, mover, agrupar e duplicar
//  QUALQUER layer junto com as outras. Com hierarquia de classes, "mover 8
//  layers de tipos diferentes" viraria 8 caminhos de código, e cada tipo novo
//  obrigaria a revisitar todos. Com uma struct só, a operação é a mesma e o
//  campo que não se aplica fica no valor padrão.
//
//  O que é específico de tipo mora em `source` (AssetId) mais o bloco
//  `specific`, que é pequeno e POD. O que é universal — transform, tempo,
//  blend, tracks, efeitos, máscaras, parenting — mora direto na Layer.
//
//  Memória: uma Layer tem ~1 KB parada. 200 layers = 200 KB. O que cresce é o
//  TrackSet e as máscaras, e cresce só onde o usuário animou de verdade.
// =============================================================================
#pragma once

#include "aurea/scene3d/MaterialLobes.hpp"
#include "aurea/core/Types.hpp"
#include "aurea/core/Handle.hpp"
#include "aurea/core/Math.hpp"
#include "aurea/animation/Curve.hpp"
#include "aurea/timeline/SpatialPath.hpp"
#include "aurea/timeline/PathRig.hpp"   // lote M: feather variável, ligações de caminho
#include "aurea/effects/Parameter.hpp"
#include "aurea/vector/VectorData.hpp"
#include "aurea/text/Captions.hpp"
#include "aurea/text/TextTexture.hpp"

namespace aurea::rig { struct MocapPreview; }   // rig/Mocap.hpp (prévia do Motion Capture)

#include <algorithm>
#include <array>
#include <cmath>
#include <memory>
#include <string>
#include <vector>

namespace aurea {

namespace tracking { struct CameraTrackData; struct MotionTrackData; }

/// Transform de uma layer. Sempre guardado como valor estático aqui; quando
/// animado, o TrackSet sobrepõe. Manter os dois evita caso especial: uma layer
/// nunca animada lê direto daqui sem passar por avaliação.
struct Transform {
    Vec3 position{0.0f, 0.0f, 0.0f};
    Vec3 scale{1.0f, 1.0f, 1.0f};
    Vec3 rotation{0.0f, 0.0f, 0.0f};      ///< Euler ZYX, graus — como a UI mostra
    Vec3 anchor{0.0f, 0.0f, 0.0f};        ///< ponto de pivô, em espaço da layer
    f32  opacity = 1.0f;
    f32  skewX   = 0.0f;
    f32  skewY   = 0.0f;

    /// Motion blur por layer. Multiplicado pelo global da composição.
    f32  motionBlurAmount = 1.0f;
    bool motionBlurEnabled = false;

    /// Matriz local já resolvida para o frame atual. Preenchida pela avaliação;
    /// o renderer só lê.
    Mat4 localMatrix = Mat4::identity();

    [[nodiscard]] bool operator==(const Transform& o) const noexcept {
        return position == o.position && scale == o.scale && rotation == o.rotation
            && anchor == o.anchor && opacity == o.opacity
            && skewX == o.skewX && skewY == o.skewY;
    }
};

// Efeitos: a instância (`EffectInstance`) e os parâmetros genéricos vivem em
// effects/Parameter.hpp. A layer só guarda a lista, na ordem de aplicação.

/// Máscara: caminho bezier em px da camada (0,0 = canto superior esquerdo da
/// fonte). Rasterizada na GPU (render/MaskRaster.hpp) em cobertura
/// antisserrilhada que multiplica o alfa da camada ANTES dos efeitos.
struct MaskPoint {
    Vec2 position{0.0f, 0.0f};
    /// Tangentes de bezier, relativas à posição.
    Vec2 inTangent{0.0f, 0.0f};
    Vec2 outTangent{0.0f, 0.0f};
};

/// Forma do caminho num keyframe (tempo LOCAL da camada). Entre dois keys com
/// o mesmo número de pontos, cada ponto e as tangentes interpolam; com número
/// diferente (0.5.0), o caminho menor é subdividido sem mudar a forma e os dois
/// interpolam (o mesmo morph do vetor, vector::lerp_path). Inserir/apagar
/// ponto leva a mudança a todos os keys, então isso só acontece em keys antigos.
struct MaskPathKey {
    i64 frame = 0;
    /// Curva do trecho que SAI do key (a mesma dos keys de forma; 0xFF = só `interp`).
    u8  curve = 0xFF;
    u8  easePower = 1;
    f32 bx1 = 0.33f, by1 = 0.0f, bx2 = 0.67f, by2 = 1.0f;
    u8  interp = 1;      ///< 0 segura, 1 linear, 2 suave (ease in-out)
    std::vector<MaskPoint> points;
    /// 0.5.0: 1 = este key anima o ponto; vazio = todos (como PathKey::points).
    std::vector<u8> pointMask;
};

struct Mask {
    /// Id local à layer, estável enquanto a máscara existir. Mesma razão do
    /// Effect::id: a UI fala de "esta máscara", não de "a terceira do vetor".
    u32           id = kInvalidIndex;
    std::string   name;
    MaskOperation operation = MaskOperation::Add;
    bool          inverted = false;
    f32           feather  = 0.0f;     ///< px da camada: largura da rampa (±2σ do gaussiano)
    f32           expansion = 0.0f;    ///< px da camada: dilata (+) / erode (−) o path
    f32           opacity  = 1.0f;
    bool          closed   = true;
    /// Queda do feather (AE "Mask Feather Falloff"): 0 suave (gaussiano, o de
    /// sempre), 1 linear (rampa reta da mesma largura). Gravado na v65.
    u8            featherFalloff = 0;
    // --- Lote M (máscaras e rig do AE; seção MaskRig do projeto) -------------
    /// Feather vertical próprio (px da camada). < 0 = o mesmo de `feather`.
    f32           featherY = -1.0f;
    /// Feather de largura variável: o raio soma ao feather da máscara e
    /// interpola ao longo da borda entre os pontos.
    std::vector<MaskFeatherPoint> featherPoints;
    /// RotoBezier: as tangentes saem dos vizinhos (`rotoTension` por vértice,
    /// faltando = 1). As tangentes gravadas ficam guardadas.
    bool          rotoBezier = false;
    std::vector<f32> rotoTension;
    /// Travada: os comandos de edição recusam. Oculta: o contorno some do
    /// palco (o recorte continua valendo).
    bool          locked = false;
    bool          hidden = false;
    /// "Points Follow Nulls": vértices que seguem a âncora de outra camada.
    std::vector<PathVertexDriver> drivers;

    std::vector<MaskPoint> points;
    /// Caminho animado: vazio = `points` parado; senão os keys mandam (e
    /// `points` guarda a última forma editada fora deles).
    std::vector<MaskPathKey> pathKeys;
    /// AE expressions (lote E): expressão do CAMINHO (o Mask Path do AE com
    /// `createPath(...)`). Vale por cima de `points`/`pathKeys`; com erro, vale
    /// o caminho de antes. Gravada na seção Expressions do projeto.
    std::shared_ptr<const expr::TrackExpression> pathExpression;
    bool pathExpressionEnabled = true;

    /// Quantos pontos o preview pode usar. Máscaras com centenas de pontos
    /// entram no modo adaptativo com uma versão simplificada.
    u32           previewPointLimit = 0;   ///< 0 = sem limite

    /// Bitmap da máscara em cache, com a chave do estado que o gerou. Enquanto
    /// a chave bate, não há re-rasterização.
    u64           cacheKey = 0;
};

/// Blocos de dado específico de tipo. Mantidos pequenos e POD.
/// Seletor do animador de texto: quanto cada unidade está "dentro".
struct TextSelector {
    u8   basedOn = 0;       ///< 0 caractere, 1 palavra, 2 linha, 3 caractere sem espaços
    u8   type = 0;          ///< TextSelectorType
    u8   shape = 0;         ///< 0 quadrado, 1 rampa sobe, 2 rampa desce, 3 triângulo, 4 redondo, 5 suave
    bool randomOrder = false;
    /// Semente (inteira). 1.2.0.1: f32 para ser o valor parado da trilha
    /// kSelSeed (animável); no arquivo continua u32. Use text::selector_seed.
    f32  seed = 1.0f;
    f32  start = 0.0f, end = 100.0f, offset = 0.0f;   ///< %
    f32  amount = 100.0f, easeHigh = 0.0f, easeLow = 0.0f;
    f32  wiggleRate = 2.0f;                           ///< variações por segundo
    // 0.5.0, animador universal (seção v59 do projeto).
    bool enabled = true;
    u8   mode = 0;          ///< TextSelectorMode, como este seletor entra no resultado dos de cima
    u8   units = 0;         ///< 0 %, 1 índice
    bool lockDimensions = false;
    f32  smoothness = 100.0f;                         ///< % (forma quadrada)
    f32  wiggleMin = -100.0f, wiggleMax = 100.0f;     ///< %
    f32  correlation = 50.0f;                         ///< %
    f32  temporalPhase = 0.0f, spatialPhase = 0.0f;   ///< graus
    Vec3 exprAmount{100.0f, 100.0f, 100.0f};          ///< % por eixo; a expressão fica na trilha
    f32  overlap = 0.0f;                              ///< % (varredura)
};

enum TextSelectorType : u8 {
    kTextSelectorRangeLegacy = 0,   ///< projetos até v58: rampas sem saturar fora do intervalo
    kTextSelectorWiggleLegacy = 1,
    kTextSelectorRange = 2,         ///< Range Selector
    kTextSelectorExpression = 3,    ///< Expression Selector
    kTextSelectorSweep = 4,         ///< janela do Transformar texto do Motion
    kTextSelectorWiggly = 5,        ///< Wiggly Selector
};
enum TextSelectorMode : u8 {
    kTextModeAdd = 0, kTextModeSubtract, kTextModeIntersect, kTextModeMin, kTextModeMax, kTextModeDifference,
    kTextModeReplace,               ///< só migração: o seletor de expressão antigo trocava o valor de cima
};

enum TextAnimProp : u32 {
    kTextPropPosition = 1u << 0, kTextPropScale = 1u << 1, kTextPropRotation = 1u << 2, kTextPropOpacity = 1u << 3,
    kTextPropTracking = 1u << 4, kTextPropBlur = 1u << 5, kTextPropSkew = 1u << 6, kTextPropStrokeWidth = 1u << 7,
    kTextPropCharOffset = 1u << 8, kTextPropFill = 1u << 9, kTextPropStroke = 1u << 10,
    kTextPropAnchor = 1u << 11, kTextPropLineSpacing = 1u << 12, kTextPropFillHsb = 1u << 13, kTextPropFillOpacity = 1u << 14,
    kTextPropReveal = 1u << 15, kTextPropRandomize = 1u << 16, kTextPropSpacing = 1u << 17,
    // v70: o restante do animador do After Effects.
    kTextPropStrokeHsb = 1u << 18, kTextPropStrokeOpacity = 1u << 19, kTextPropCharValue = 1u << 20,
    kTextPropLineAnchor = 1u << 21,
};
/// Todos os bits de TextAnimProp (o que entra de arquivo, preset ou interface).
inline constexpr u32 kTextPropMask = (1u << 22) - 1u;

/// Animador de texto: seletor + propriedades (valor com a unidade toda dentro).
struct TextAnimator {
    std::string  name;
    bool         enabled = true;
    TextSelector selector;
    u32  props = 0;                        ///< TextAnimProp
    Vec3 position{0.0f, 0.0f, 0.0f};       ///< px (Z = profundidade por caractere)
    Vec2 scale{100.0f, 100.0f};            ///< %
    Vec3 rotation{0.0f, 0.0f, 0.0f};       ///< graus (X/Y = 3D por caractere)
    f32  opacity = 100.0f;                 ///< %
    f32  tracking = 0.0f;                  ///< px entre caracteres
    f32  blur = 0.0f, skew = 0.0f, strokeWidth = 0.0f, charOffset = 0.0f;
    /// AE animation (v68): eixo da inclinação (graus; o Skew Axis do AE). Antes
    /// só existia como trilha (importação do AE); agora tem valor parado.
    f32  skewAxis = 0.0f;
    Vec4 fill{1.0f, 1.0f, 1.0f, 1.0f};     ///< sRGB
    Vec4 stroke{0.0f, 0.0f, 0.0f, 1.0f};
    // 0.5.0, animador universal (seção v59 do projeto).
    std::vector<TextSelector> moreSelectors;   ///< `selector` é o primeiro; estes vêm depois, na ordem
    u8   rig = 0;                              ///< 0 modelo AE, 1 modelo do Motion (matrizes do Transformar texto)
    u8   rigAnchor = 0;                        ///< rig 1: 0 camada, 1 componente
    u8   anchorGrouping = 0;                   ///< 0 caractere, 1 palavra, 2 linha, 3 tudo
    Vec2 groupAlign{0.0f, 0.0f};               ///< %
    Vec2 anchor{0.0f, 0.0f};                   ///< px
    Vec2 lineSpacing{0.0f, 0.0f};              ///< px por linha
    f32  fillHue = 0.0f, fillSaturation = 0.0f, fillBrightness = 0.0f, fillOpacity = 100.0f;
    // Conteúdo, antes do layout (o que eram os efeitos de progresso, aleatório e espaçamento).
    u8   cursor = 0;
    bool cursorBlink = false;
    u8   charset = 0;
    bool preserveSpace = true;
    f32  randAmount = 100.0f, randEvolution = 0.0f, randSeed = 0.0f;
    f32  letterSpacing = 0.0f, lineSpacingEm = 100.0f;
    /// v60: 1 = formas, ease, subtrair e pivôs medidos no After Effects; 0 = a
    /// matemática anterior, para projetos gravados antes não mudarem de aparência.
    u8   aeModel = 1;
    // v65, o restante das propriedades do animador do After Effects.
    f32  strokeHue = 0.0f, strokeSaturation = 0.0f, strokeBrightness = 0.0f, strokeOpacity = 100.0f;
    f32  charValue = 0.0f;                     ///< Valor de caractere: código Unicode que substitui a letra
    u8   charRange = 0;                        ///< 0 preserva maiúsculas e dígitos, 1 Unicode completo
    /// Tipo de tracking: 0 antes e depois, 1 antes, 2 depois. O padrão é 2 porque
    /// o Aurea sempre empurrou só as letras seguintes (projetos antigos iguais).
    u8   trackingType = 2;
    f32  lineAnchor = 0.0f;                    ///< % da linha que fica parada com o tracking (0 esquerda)
    /// v72, alinhamento de caractere (Character Alignment do AE): onde a letra
    /// trocada pelo deslocamento/valor de caractere fica na vaga da original —
    /// 0 esquerda, 1 centro, 2 direita — ou 3 ajustar kerning (o layout refeito
    /// com o avanço da letra nova; o que o Aurea sempre fez, padrão dos antigos).
    u8   charAlign = 3;
    /// 1.1.5, animação pronta da Edição (text/TextMotion.hpp): 0 = animador
    /// comum; senão o id da animação, que usa só o seletor (base, ordem,
    /// semente), o progresso e os ajustes abaixo.
    u16  motion = 0;
    f32  motionProgress = 100.0f;              ///< %
    f32  motionParams[8] = {};
};

/// Animador de CAMADA (qualquer tipo): entrada "a partir de" — a camada (ou
/// cada letra/palavra/linha do texto) sai do estado `from*` e chega no próprio
/// transform conforme o PROGRESSO (0..100 %, keyframes na trilha
/// LayerAnimParam/kProgress). Cada unidade anda atrasada `delayMs` da anterior;
/// `strength` escala o quanto do "from" vale. Saída = o progresso vai de 100 a
/// 0 no FIM da camada e a ordem das unidades se inverte. Wiggle = ruído
/// suave por unidade, somado por cima. Avaliação: timeline/LayerAnimator.hpp.
struct LayerAnimator {
    std::string name;
    bool enabled = true;
    u8   unit = 0;              ///< 0 camada inteira, 1 letra, 2 palavra, 3 linha (só texto)
    bool exit = false;          ///< animação de saída (keyframes no fim, 100 → 0; ordem invertida)
    /// Loop: o relógio de cada unidade vai e volta no trecho dos keyframes do
    /// progresso (0 → 100 → 0…), com o atraso entre unidades — onda contínua.
    /// Gravado no bit alto do byte de `ease` (sem mudar a versão do arquivo).
    bool loop = false;
    u8   ease = 1;              ///< 0 linear, 1 suave (sai rápido), 2 entra e sai, 3 passa do ponto
    bool scaleSeparated = false;///< escala Y própria (senão Y = X)
    u32  wiggleSeed = 0;
    f32  progress = 100.0f;     ///< % (valor parado, sem keyframe)
    f32  strength = 100.0f;     ///< %
    f32  delayMs = 80.0f;       ///< entre unidades
    f32  fromOpacity = 0.0f;    ///< %
    f32  fromPosX = 0.0f, fromPosY = 0.0f;       ///< px
    f32  fromScale = 100.0f, fromScaleY = 100.0f;///< %
    f32  fromRotation = 0.0f, fromRotX = 0.0f, fromRotY = 0.0f;   ///< graus
    f32  fromTracking = 0.0f;   ///< px entre letras (texto)
    f32  wigglePosX = 0.0f, wigglePosY = 0.0f;   ///< px
    f32  wiggleScale = 0.0f;    ///< %
    f32  wiggleRotation = 0.0f; ///< graus
    f32  wiggleSpeed = 2.0f;    ///< variações por segundo
    f32  wiggleHold = 0.0f;     ///< % de cada variação parado
    // 0.5.0 (v57): ONDA — oscilação periódica somada por cima, o "animador
    // automático" do Alight Motion (float.sine, float.sine.mult, v2d.sine,
    // v2d.tri) com as unidades do After Effects: frequência em Hz (ciclos por
    // segundo, como Math.sin(time·f·2π)) e fase em graus. No texto, cada
    // unidade anda atrasada `delayMs`: a onda corre pelas letras.
    u8   waveShape = 0;         ///< 0 seno, 1 triângulo
    f32  wavePosX = 0.0f, wavePosY = 0.0f;       ///< px (amplitude)
    f32  waveFreqX = 1.0f, waveFreqY = 1.0f;     ///< Hz
    f32  waveRotation = 0.0f;   ///< graus (amplitude)
    f32  waveRotFreq = 1.0f;    ///< Hz
    f32  waveScale = 0.0f;      ///< % (amplitude)
    f32  waveScaleFreq = 1.0f;  ///< Hz
    /// Pulso da opacidade: multiplica entre `low` e `high` % (100/100 = desligado).
    f32  waveOpacityLow = 100.0f, waveOpacityHigh = 100.0f;
    f32  waveOpacityFreq = 1.0f;///< Hz
    f32  wavePhase = 0.0f;      ///< graus (desloca todos os canais da onda)

    [[nodiscard]] bool has_wiggle() const noexcept {
        return wigglePosX != 0.0f || wigglePosY != 0.0f || wiggleScale != 0.0f || wiggleRotation != 0.0f;
    }
    [[nodiscard]] bool has_wave() const noexcept {
        return wavePosX != 0.0f || wavePosY != 0.0f || waveRotation != 0.0f || waveScale != 0.0f
            || waveOpacityLow != 100.0f || waveOpacityHigh != 100.0f;
    }
};

/// Trecho com estilo próprio (rich text): caracteres [start, end) do texto.
struct TextSpan {
    u32  start = 0, end = 0;
    bool hasColor = false;
    Vec4 color{1.0f, 1.0f, 1.0f, 1.0f};
    u16  weight = 0;        ///< 0 = o do texto; 700 = negrito…
    f32  scale = 1.0f;      ///< tamanho relativo ao do texto
};

/// AE animation (timeline v68): key do TEXTO-FONTE (o "Source Text" do After
/// Effects). Sempre congelado (hold): do quadro LOCAL `frame` até o próximo key
/// a camada mostra este conteúdo, com estes trechos e este estilo. Antes do
/// primeiro key vale o primeiro (como no AE). Trilha virtual
/// `TrackProperty::TextSource`; a amostragem é `text::apply_source_text`.
struct TextKey {
    i64         frame = 0;
    std::string content;
    std::vector<TextSpan> spans;
    f32         size = 72.0f;
    Vec4        color{1.0f, 1.0f, 1.0f, 1.0f};
    f32         strokeWidth = 0.0f;
    Vec4        strokeColor{0.0f, 0.0f, 0.0f, 1.0f};
    std::string fontFamily;
    u16         fontWeight = 400;
    bool        fontItalic = false;
    std::string fontPath;
    u32         alignment = 0;
};

/// Valores do texto dinâmico na ponte (`Engine::set_text_dynamic`).
inline constexpr u32 kTextDynamicValues = 10;

struct TextData {
    std::string content  = "Texto";
    FontId      font{};
    /// Fonte: família + peso + itálico (fontes do aparelho, portável entre
    /// aparelhos) e, para fonte importada, o arquivo no projeto ("docs:…").
    /// Vazio = fonte padrão do aparelho.
    std::string fontFamily;
    u16         fontWeight = 400;
    bool        fontItalic = false;
    std::string fontPath;
    f32         size     = 72.0f;
    Vec4        color{1.0f, 1.0f, 1.0f, 1.0f};
    f32         strokeWidth = 0.0f;
    Vec4        strokeColor{0.0f, 0.0f, 0.0f, 1.0f};
    /// v70, "Preenchimento e traço" do AE: 0 todos os preenchimentos sobre todos
    /// os traços (o que o Aurea sempre fez), 1 por caractere, 2 todos os traços
    /// sobre todos os preenchimentos.
    u8          renderOrder = 0;
    u32         alignment = 0;         ///< 0 esquerda, 1 centro, 2 direita
    f32         lineHeight = 1.2f;
    f32         tracking   = 0.0f;     ///< thousandths of an em (tracking * size / 1000 pixels)
    bool        rtl        = false;
    bool        autoSize   = true;
    Rect        box{0.0f, 0.0f, 800.0f, 200.0f};   ///< quando autoSize == false
    /// Caixa: 0 texto de ponto (largura automática), 1 parágrafo (quebra na
    /// largura, altura automática), 2 caixa fixa (quebra e corta), 3 caixa fixa
    /// que encolhe o texto para caber.
    u32         boxMode = 0;
    std::vector<TextSpan> spans;
    /// Fundo atrás do texto (caixa arredondada) e sombra projetada.
    bool        background = false;
    Vec4        backgroundColor{0.0f, 0.0f, 0.0f, 0.6f};
    f32         backgroundPadding = 14.0f;
    f32         backgroundRadius = 10.0f;
    bool        shadow = false;
    Vec4        shadowColor{0.0f, 0.0f, 0.0f, 0.6f};
    Vec2        shadowOffset{4.0f, 6.0f};
    f32         shadowBlur = 6.0f;

    /// Text Animator: pilha de animadores (os valores animados moram na
    /// TrackSet da camada como TrackProperty::TextAnimParam).
    std::vector<TextAnimator> animators;

    /// Legenda gerada da fala de outra camada (id empacotado; 0 = texto comum).
    /// Gerar de novo substitui as legendas daquela camada.
    u64         captionSource = 0;

    /// Texto no caminho: camada vetorial-guia (id empacotado; 0 = linha reta).
    /// O primeiro caminho dela, no espaço da composição, conduz a linha de
    /// base; `pathOffset` = margem inicial (px ao longo do caminho);
    /// `pathPerpendicular` gira cada letra pela tangente; `pathReverse`
    /// percorre o caminho ao contrário.
    u64         pathLayer = 0;
    f32         pathOffset = 0.0f;
    bool        pathPerpendicular = true;
    bool        pathReverse = false;
    /// Máscara DESTA camada como caminho (id da máscara; vale mais que
    /// `pathLayer`). Usada como caminho, ela não recorta o texto.
    u32         pathMask = kInvalidIndex;
    /// Margem final (px antes do fim do caminho). As margens seguem o
    /// alinhamento do parágrafo, como no Text on Path do After Effects:
    /// esquerda parte da inicial, direita termina na final, centro fica no
    /// meio das duas. `pathForceAlign` espalha cada linha da inicial à final.
    f32         pathLastMargin = 0.0f;
    bool        pathForceAlign = false;
    /// 0.4.6 (v53): TEXTO DINÂMICO. Ligado, as marcas no texto viram valores a
    /// cada quadro (text::expand_dynamic): {#} = contador de `counterFrom` a
    /// `counterTo` ao longo da duração da camada (curva `counterEase`),
    /// {tc} = timecode HH:MM:SS:QQ da composição, {t} = M:SS, {f} = quadro.
    bool        dynamic = false;
    f64         counterFrom = 0.0;
    f64         counterTo = 100.0;
    u8          counterDecimals = 0;          ///< 0..6
    bool        counterGrouping = true;       ///< separador de milhar (1.000)
    u8          counterEase = static_cast<u8>(Interpolation::Linear);
    /// 1.1.5: alças ou parâmetros da curva do contador (x1, y1, x2, y2).
    Vec4        counterCurve{0.42f, 0.0f, 0.58f, 1.0f};
    /// Projeto de antes da v49: a letra ia para margem + posição na caixa
    /// (o alinhamento não contava). Fica assim até mexerem no caminho.
    bool        pathLegacyLayout = false;
    /// AE animation (v68): keys do texto-fonte, em ordem de `frame` (vazio =
    /// o texto acima vale o tempo todo; projeto antigo abre assim).
    std::vector<TextKey> sourceKeys;
    /// 0.5.2 (v69): preenchimento com TEXTURA (text/TextTexture.hpp). Padrão =
    /// cor lisa: projeto antigo abre igual.
    TextTexture texture;
    /// v70: expressão do texto-fonte (o "Source Text" com expressão do AE). O
    /// resultado troca o conteúdo no instante (depois do key do texto-fonte);
    /// erro = vale o texto. Imutável e dividida entre cópias, como na trilha.
    std::shared_ptr<const expr::TrackExpression> sourceExpression;
    bool sourceExpressionEnabled = true;
    /// v72, mistura entre caracteres (Inter-Character Blending do AE, em "Mais
    /// opções"): o BlendMode (valor de core/Types.hpp) com que cada letra entra
    /// sobre as anteriores onde elas se sobrepõem. 0 = Normal (o caminho de sempre).
    u16 interCharBlend = 0;
    /// Transitório (não gravado): vaga de cada código do `content` depois da
    /// etapa de conteúdo (text::apply_text_content). 0 = sem vaga; senão
    /// (código original & 0x1FFFFF) | ((alinhamento + 1) << 24): o layout mede o
    /// avanço da letra original e põe a nova dentro dele (Character Alignment).
    std::vector<u32> charSlots;
};

struct ShapeData {
    /// 0 retângulo (cantos arredondados), 1 elipse, 2 caminho, 3 polígono
    /// regular, 4 estrela, 5 cruz, 6 anel, 7 fatia, 8 flor, 9 seta,
    /// 10 triângulo retângulo, 12 trapézio, 13 paralelogramo, 14 engrenagem
    /// (pontas = dentes, innerRadius = cubo), 15 seta dupla, 16 linha,
    /// 17 losango, 18 coração, 19 selo, 20 arco, 21 balão de fala, 22 raio,
    /// 23 onda, 24 blob (shaders/shape/shape.frag; nomes em
    /// timeline/ShapeGeometry.hpp), 11 vetorial
    /// (kShapeVector: grupos em `vector`, vector/Vector.hpp).
    u32  shapeType = 0;
    Rect bounds{0.0f, 0.0f, 200.0f, 200.0f};
    f32  cornerRadius = 0.0f;
    f32  points = 5.0f;        ///< estrela/polígono
    f32  innerRadius = 0.5f;
    Vec4 fillColor{1.0f, 1.0f, 1.0f, 1.0f};
    Vec4 strokeColor{0.0f, 0.0f, 0.0f, 0.0f};
    f32  strokeWidth = 0.0f;
    bool filled = true;
    // (B4) O trim das formas paramétricas saiu do modelo: nada o escrevia e o
    // render não o lia. O arquivo guarda os 4 campos no mesmo lugar (padrões);
    // o trim de verdade é o do grupo vetorial (VectorGroup::trim).
    /// Pontos livres para shapeType == path.
    std::vector<Vec2> path;
    /// Camada vetorial (shapeType == kShapeVector).
    VectorData vector;
    // --- v44: parâmetros das formas paramétricas (timeline/ShapeGeometry.hpp,
    // índices 7..14 de ShapeSetParam). Negativo = "o padrão da forma"
    // (shape::default_param): projeto antigo abre igual.
    f32  depth = -1.0f;        ///< entalhe/saliência/dente/pétala/variação (0..1)
    f32  tip = 0.5f;           ///< cintura do losango, ponta do balão, inclinação do raio (0..1)
    f32  thickness = -1.0f;    ///< espessura da linha, do arco e da onda (0..1)
    f32  sweep = 270.0f;       ///< abertura da fatia e do arco (graus)
    f32  head = -1.0f;         ///< ponta da seta (fração da largura)
    f32  shaft = 0.44f;        ///< haste da seta (fração da altura)
    f32  amplitude = 1.0f;     ///< amplitude da onda (0..1 da folga)
    f32  seed = 0.0f;          ///< variante do blob
    // --- Omega aparência (P1-4, timeline v51): preenchimento em degradê. As
    // cores são sRGB reto (como fillColor); as pontas são RELATIVAS à caixa da
    // forma (0..1, origem no canto superior esquerdo). Animáveis pelas trilhas
    // ShapeParam 32.. (timeline/ShapeFill.hpp). Projeto antigo: cor sólida.
    u8   fillKind = 0;         ///< 0 cor sólida (fillColor), 1 degradê
    u8   gradType = 0;         ///< 0 linear, 1 radial, 2 angular
    Vec4 gradColor0{1.0f, 1.0f, 1.0f, 1.0f};
    Vec4 gradColor1{0.0f, 0.0f, 0.0f, 1.0f};
    Vec2 gradStart{0.0f, 0.5f};
    Vec2 gradEnd{1.0f, 0.5f};
};

struct CameraData {
    Vec2 trackingSourceSize{};     ///< solved video's source pixels; zero = regular camera
    f32 fov           = 50.0f;      ///< graus (VERTICAL) — a projeção parada da câmera
    f32 focalLength   = 35.0f;      ///< mm — sincronizado com fov (sensor full frame, ver abaixo)
    f32 nearPlane     = 1.0f;
    f32 farPlane      = 10000.0f;
    f32 focusDistance = 1000.0f;    ///< px do mundo, ao longo do eixo ótico (plano de foco)
    f32 aperture      = 2.8f;       ///< f-stop
    /// Câmera ativa da composição. Só uma por vez.
    bool active = true;
    // --- v33: lente --------------------------------------------------------------
    /// Profundidade de campo (desfoque pela distância ao plano de foco).
    bool dofEnabled = false;
    /// Força do desfoque: × o círculo de confusão da lente fina (1 = físico).
    f32 blurAmount = 1.0f;
    /// Timeline v47: the active camera also projects visual 2D layers below it.
    /// Older documents retain their original 3D-only camera behavior.
    bool affectsLayersBelow = false;
    /// 0.4.6 (v53): câmera PARALELA (ortográfica): sem perspectiva; o
    /// enquadramento no plano das camadas 2D (z = 0) é o mesmo da perspectiva.
    bool parallel = false;
    /// AE animation (v68): câmera de DOIS NÓS. Ligada, a câmera mira o Ponto de
    /// Interesse `poi` (px do espaço do pai, como a posição; animável pelas
    /// trilhas CameraPoiX/Y/Z) e a rotação X/Y/Z vale por cima da mira.
    bool twoNode = false;
    Vec3 poi{0.0f, 0.0f, 0.0f};
    LayerId lookTarget{};
};

/// LENTE: sensor full frame 36 × 24 mm. A projeção do Aurea é por FOV
/// VERTICAL (reverse_z_perspective recebe fovY), então a dimensão que vale é a
/// ALTURA do sensor, 24 mm: FOV = 2·atan(24 / (2·f)). 50 mm → 26,99°;
/// 24 mm → 53,13°. A largura (36 mm) sai sozinha do aspecto da composição.
inline constexpr f32 kCameraSensorHeightMm = 24.0f;
inline constexpr f32 kCameraFocalMinMm = 4.0f;
inline constexpr f32 kCameraFocalMaxMm = 1200.0f;
/// FOV vertical (graus) de uma distância focal (mm).
[[nodiscard]] inline f32 camera_fov_from_focal(f32 focalMm) noexcept {
    const f32 f = std::clamp(focalMm, kCameraFocalMinMm, kCameraFocalMaxMm);
    return 2.0f * std::atan(kCameraSensorHeightMm / (2.0f * f)) / kDeg2Rad;
}
/// Distância focal (mm) de um FOV vertical (graus) — o inverso exato.
[[nodiscard]] inline f32 camera_focal_from_fov(f32 fovDeg) noexcept {
    const f32 half = std::clamp(fovDeg, 0.1f, 179.0f) * 0.5f * kDeg2Rad;
    return std::clamp(0.5f * kCameraSensorHeightMm / std::tan(half), kCameraFocalMinMm, kCameraFocalMaxMm);
}

enum class LightKind : u8 { Directional = 0, Point, Spot, Ambient };

struct LightData {
    LightKind kind = LightKind::Directional;
    Vec4 color{1.0f, 1.0f, 1.0f, 1.0f};
    f32  intensity  = 1.0f;
    f32  range      = 1000.0f;
    f32  coneAngle  = 45.0f;
    f32  penumbra   = 0.2f;
    bool castShadows = false;
    f32  shadowBias = 0.001f;
    f32  shadowStrength = 1.0f;
};

// Per-layer factors over the immutable imported material. Mask bits select
// R/G/B/A/metallic/roughness; unselected components retain the asset value.
struct MaterialOverride {
    u32 materialIndex = 0;
    u32 mask = 0;
    Vec4 baseColor{1.0f, 1.0f, 1.0f, 1.0f};
    f32 metallic = 1.0f;
    f32 roughness = 1.0f;
    /// TEXTURA DO MATERIAL (0.3.6, v52): a imagem de cor deste material
    /// trocada por uma IMAGEM do projeto (AssetId empacotado) ou por uma
    /// CAMADA da mesma composição (LayerId empacotado), renderizada a cada
    /// quadro. 0 = nada; as duas nunca valem juntas (a última escolha vence).
    u64 textureImage = 0;
    u64 textureLayer = 0;
    /// EMISSÃO (v76; painel 3D › Material): a luz própria do material —
    /// cor linear (bits 6..8 da máscara) e a força (bit 9, 0..
    /// kMaterialEmissionMax). Sem esses bits vale a do arquivo, como antes.
    Vec3 emissive{0.0f, 0.0f, 0.0f};
    f32 emissiveStrength = 1.0f;
    /// Persistent ID of the procedural surface finish. Zero leaves the asset's finish unchanged.
    u32 finishProfile = 0;
    /// MATERIAL AVANÇADO (v88; MaterialLobes.hpp): verniz, vidro, tecido, desenho e
    /// imperfeições, nos bits 10..29 da máscara.
    scene3d::LobeValues lobes = scene3d::neutral_lobes();
    [[nodiscard]] bool has_texture() const noexcept { return textureImage != 0 || textureLayer != 0; }
};

/// Canais do ajuste de material (o paramIndex de TrackProperty::MaterialParam
/// e o bit da máscara): 0..2 cor, 3 opacidade, 4 metal, 5 rugosidade e, na
/// v76, 6..8 cor da emissão e 9 força da emissão. Só se acrescenta no fim.
/// Os canais do material avançado (scene3d::MaterialLobe) continuam a lista.
inline constexpr u32 kMaterialBaseParamCount = scene3d::kFirstMaterialLobe;
inline constexpr u32 kMaterialParamCount = static_cast<u32>(scene3d::MaterialLobe::Count);
inline constexpr u32 kMaterialParamMask = (1u << kMaterialParamCount) - 1u;
/// Os bits da emissão (cor + força).
inline constexpr u32 kMaterialEmissionMask = 0x3C0u;
inline constexpr f32 kMaterialEmissionMax = 20.0f;
inline constexpr u32 kMaterialLobeMask = kMaterialParamMask & ~((1u << kMaterialBaseParamCount) - 1u);
/// Teto e piso de cada canal: a força da emissão passa de 1, o IOR começa em 1.
[[nodiscard]] constexpr f32 material_param_max(u32 param) noexcept {
    if (param >= kMaterialBaseParamCount && param < kMaterialParamCount) return scene3d::kLobeRanges[param - kMaterialBaseParamCount].maximum;
    return param == 9 ? kMaterialEmissionMax : 1.0f;
}
[[nodiscard]] constexpr f32 material_param_min(u32 param) noexcept {
    return param >= kMaterialBaseParamCount && param < kMaterialParamCount ? scene3d::kLobeRanges[param - kMaterialBaseParamCount].minimum : 0.0f;
}
[[nodiscard]] inline f32 material_override_field(const MaterialOverride& o, u32 param) noexcept {
    if (param >= kMaterialBaseParamCount && param < kMaterialParamCount) return o.lobes[param - kMaterialBaseParamCount];
    switch (param) {
        case 0: return o.baseColor.x; case 1: return o.baseColor.y; case 2: return o.baseColor.z;
        case 3: return o.baseColor.w; case 4: return o.metallic; case 5: return o.roughness;
        case 6: return o.emissive.x; case 7: return o.emissive.y; case 8: return o.emissive.z;
        default: return o.emissiveStrength;
    }
}
inline void set_material_override_field(MaterialOverride& o, u32 param, f32 v) noexcept {
    if (param >= kMaterialBaseParamCount && param < kMaterialParamCount) { o.lobes[param - kMaterialBaseParamCount] = v; return; }
    switch (param) {
        case 0: o.baseColor.x = v; break; case 1: o.baseColor.y = v; break; case 2: o.baseColor.z = v; break;
        case 3: o.baseColor.w = v; break; case 4: o.metallic = v; break; case 5: o.roughness = v; break;
        case 6: o.emissive.x = v; break; case 7: o.emissive.y = v; break; case 8: o.emissive.z = v; break;
        default: o.emissiveStrength = v; break;
    }
}

/// MOSTRAR INTERIOR (dupla face) de um objeto 3D. Gravado no projeto (v43);
/// o número é contrato de arquivo.
enum class ModelInterior : u8 {
    Auto = 0,   ///< forma 3D pronta mostra; modelo importado e texto 3D seguem o material do arquivo
    On   = 1,   ///< todas as faces de trás desenhadas (normal invertida, a mesma textura)
    Off  = 2,   ///< faces de trás recortadas (salvo material de dupla face do próprio arquivo)
};
/// O objeto mostra o lado de dentro? `shapeParts` = o asset é uma forma 3D
/// pronta (SceneAsset::shapeParts): entrar no cubo mostra a imagem por dentro.
[[nodiscard]] constexpr bool model_interior_visible(ModelInterior mode, bool shapeParts) noexcept {
    return mode == ModelInterior::On || (mode == ModelInterior::Auto && shapeParts);
}

struct Model3DData {
    AssetId scene{};
    /// Metros do modelo → pixels da composição, e o centro da caixa do modelo
    /// (pivô). Definidos no import para o modelo APARECER enquadrado; a escala
    /// da layer continua 100% para o usuário.
    f32     unitScale = 1.0f;
    Vec3    pivot{0.0f, 0.0f, 0.0f};
    i32     animationClip = -1;
    f32     timeScale = 1.0f;
    /// EVOLUÇÃO do clipe (v75; painel 3D › Animação): 0..1 do clipe escolhido,
    /// valor parado da trilha TrackProperty::ModelAnimProgress. Negativo (o
    /// padrão, e todo projeto antigo) = o clipe toca sozinho com o tempo da
    /// camada × `timeScale`, como sempre.
    f32     animProgress = -1.0f;
    /// REPETIR (v75): tocando sozinho, o clipe recomeça ao acabar (o padrão de
    /// sempre); falso = para no último quadro do clipe.
    bool    animLoop = true;
    /// COMEÇAR EM (v76): tocando sozinho, o clipe começa nesta fração (0..1)
    /// dele no início da camada. 0 = o começo (o de sempre).
    f32     animStart = 0.0f;
    /// DE TRÁS PARA FRENTE (v76): tocando sozinho, o clipe corre do fim ao começo.
    bool    animReverse = false;
    /// IDA E VOLTA (v76): tocando sozinho, vai até o fim e volta (o laço tem o
    /// dobro da duração; sem Repetir, para de volta no começo).
    bool    animPingPong = false;
    bool    castShadows = true;
    bool    receiveShadows = true;
    bool    unlitColors = false;
    /// Relatório #21 (v86): a luz da cena vale mesmo nos materiais que o ARQUIVO marca
    /// como sem iluminação (KHR_materials_unlit, FBX unlit). Falso = o de antes (o
    /// arquivo manda; projeto antigo abre igual). Ligado em toda importação nova e ao
    /// editar uma luz da mesma composição — antes só mexer no metálico/rugosidade
    /// fazia a luz aparecer no objeto.
    bool    sceneLightsFileUnlit = false;
    /// v88: as extensões de material do ARQUIVO (tecido, vidro com espessura,
    /// anisotropia, filme fino…) e um palpite melhor para o material que ele não
    /// descreve. Falso = o de antes (projeto antigo abre igual); toda importação
    /// nova que precisa dele nasce ligada.
    bool    fileLobes = false;
    /// Mostrar interior (dupla face) — ver ModelInterior.
    ModelInterior interior = ModelInterior::Auto;
    /// Índices de LOD forçado, ou -1 para automático por tamanho na tela.
    i32     forcedLod = -1;
    std::vector<MaterialOverride> materials;
    /// Motion Capture (0.3.6 BETA): prévia TRANSITÓRIA — o personagem toca a
    /// captura no preview sem gravar keys (rig/Mocap.hpp). Nunca é salva; o
    /// motor a tira ao aplicar à timeline, ao sair do painel ou ao trocar a sessão.
    std::shared_ptr<const rig::MocapPreview> mocapPreview;
};

/// Forma do emissor (Aurea Particular). Todas amostradas em forma fechada no
/// shader: nenhuma precisa de malha, de textura ou de estado de simulação.
enum class ParticleEmitter : u32 {
    Point = 0,    ///< um ponto (o centro do emissor)
    Box,          ///< caixa: largura × altura × profundidade
    Sphere,       ///< esfera oca; `emitFill` enche o volume
    Disc,         ///< disco no plano XY
    Line,         ///< segmento orientado por `emitterRotation`
    Grid,         ///< grade `gridX` × `gridY` de pontos
    // 8.2 — emissores a partir de outra coisa da cena (`emitterSource`):
    Layer,        ///< pixels opacos de uma camada (superfície ou borda, `emitFrom`)
    Text,         ///< os glifos de uma camada de texto
    Path,         ///< o caminho da 1ª máscara (ou do vetor) de uma camada
    Mesh,         ///< vértices / superfície / arestas de um modelo 3D
    WorldExplosive, ///< spherical producer, isotropic 3D velocity
    WorldJet,       ///< spherical producer, directional 3D cone
    WorldVortex,    ///< spherical producer, rotating 3D flow
    WorldBox,       ///< box producer with scattered light trails
    /// Camada de partículas do Particular (o sistema do app antigo, efeito
    /// `aurea.generate.particular`): a camada não desenha nada por si — a
    /// imagem dela é transparente e o efeito desenha as partículas. Ver
    /// effects/Particular.hpp.
    Particular,
    Count,
};

/// Como a partícula é desenhada.
enum class ParticleShape : u32 {
    Circle = 0,   ///< disco macio
    Square,       ///< quadrado
    Streak,       ///< esticada no sentido da velocidade (rastro de faísca)
    Soft,         ///< brilho radial bem suave (poeira, luz)
    Texture,      ///< imagem do projeto (`textureAsset`)
    Mesh,         ///< malha 3D instanciada (`meshSource`)
    Crystal,      ///< faceted luminous shard with a soft halo
    Money,        ///< built-in instanced banknote mesh
    Count,
};

/// O que a partícula faz ao encontrar o plano de colisão.
enum class ParticleCollision : u32 {
    None = 0,
    Plane,        ///< plano horizontal em `collisionY`
    Sphere,       ///< esfera em `collisionCenter`, raio `collisionRadius` (quica por fora)
    Box,          ///< caixa em `collisionCenter`, tamanho `collisionBox` (quica por fora)
    Count,
};

/// Os parâmetros que a UI pode escrever, um a um.
///
/// O NÚMERO É CONTRATO com o Kotlin e com os presets salvos: reordenar a lista
/// sem renumerar os dois lados faz um projeto antigo escrever no parâmetro
/// errado, em silêncio. Por isso cada valor está escrito à mão.
enum class ParticleParam : u32 {
    // Emissor
    EmitterType = 0, EmitterWidth, EmitterHeight, EmitterRadius, EmitterRotation,
    EmitterDepth, GridX, GridY, EmitFill, EmitterOffsetX, EmitterOffsetY,
    // Emissão
    Rate, Burst, Lifetime, LifeRandom, Speed, SpeedRandom, Direction, Spread,
    InheritVelocity, Seed,
    // Partícula
    ParticleType, Softness, Rotation, RotationRandom, Spin,
    // Ao longo da vida
    StartSize, EndSize, StartOpacity, EndOpacity,
    // Física
    GravityX, GravityY, GravityZ, Drag, WindX, WindY,
    Turbulence, TurbulenceScale, TurbulenceSpeed, Vortex, Attractor,
    // Rastro
    TrailLength, TrailTaper,
    // Aux
    AuxCount, AuxAt, AuxLife, AuxSpeed, AuxSize, AuxSpread,
    // Colisão
    Collision, CollisionY, CollisionBounce,
    // Render
    BlendMode, MaxParticles,
    // 8.2 (v21) — só no fim: o número é contrato.
    EmitterSpace, EmitFrom, AuxProbability, TrailWidth, TrailOpacity,
    SizeRandom, OpacityRandom, ColorRandom,
    CollisionX, CollisionZ, CollisionRadius, CollisionWidth, CollisionHeight, CollisionDepth,
    MeshScale, MeshLit,
    Count,
};

/// Sistema de partículas (Aurea Particular).
///
/// A SIMULAÇÃO É ANALÍTICA: posição, velocidade, tamanho, cor e opacidade saem
/// de uma conta fechada sobre (semente, slot, geração, tempo). Nada de estado
/// por partícula na GPU. As consequências são as que o dono exigiu:
/// determinístico (prévia = export), seek instantâneo em qualquer ponto e
/// nenhum checkpoint para guardar — não existe estado para reconstruir.
///
/// As forças que entram têm forma fechada: gravidade e vento integram direto;
/// o arrasto é exponencial; o vórtice é uma rotação; o atrator é uma mola; e a
/// turbulência é a SOMA DE SENOIDES de três eixos, que é fechada e dá o visual
/// de campo contínuo sem precisar integrar ruído.
struct ParticleData {
    // --- Emissor -------------------------------------------------------------
    u32  emitterType = 0;                     ///< ParticleEmitter
    Vec2 emitterSize{20.0f, 20.0f};           ///< largura × altura (px)
    Vec2 emitterOffset{0.0f, 0.0f};           ///< do centro da camada (px)
    f32  emitterRadius = 40.0f;               ///< esfera e disco
    f32  emitterRotation = 0.0f;              ///< graus (linha e disco)
    f32  emitterDepth = 0.0f;                 ///< espessura em Z (caixa)
    u32  gridX = 4, gridY = 4;
    bool emitFill = false;                    ///< esfera cheia em vez de casca

    // --- Emissão -------------------------------------------------------------
    f32  rate = 100.0f;                       ///< partículas por segundo
    u32  burst = 0;                           ///< extras no primeiro instante
    f32  lifetime = 2.0f;                     ///< segundos
    f32  lifeRandom = 0.25f;                  ///< ±fração da vida
    f32  speed = 200.0f;                      ///< px/s
    f32  speedRandom = 0.3f;                  ///< ±fração da velocidade
    f32  direction = -90.0f;                  ///< graus; −90 = para cima
    f32  spread = 45.0f;                      ///< graus, abertura do cone
    f32  inheritVelocity = 0.0f;              ///< 0..1 da velocidade da camada
    u32  seed = 1;

    // --- Partícula -----------------------------------------------------------
    u32  particleType = 0;                    ///< ParticleShape
    f32  softness = 0.7f;                     ///< 0 = borda dura, 1 = bem macia (0,7 = a borda de antes deste controle existir)
    f32  rotation = 0.0f;                     ///< graus
    f32  rotationRandom = 0.0f;               ///< ±graus
    f32  spin = 0.0f;                         ///< graus/s ao longo da vida

    // --- Ao longo da vida ----------------------------------------------------
    f32  startSize = 20.0f, endSize = 0.0f;
    f32  startOpacity = 1.0f, endOpacity = 0.0f;
    Vec4 startColor{1.0f, 0.85f, 0.45f, 1.0f};   ///< sRGB, reta
    Vec4 endColor{1.0f, 0.35f, 0.10f, 1.0f};

    // --- Física --------------------------------------------------------------
    Vec3 gravity{0.0f, -980.0f, 0.0f};
    f32  drag = 0.0f;                         ///< 1/s; 0 = sem arrasto
    Vec3 wind{0.0f, 0.0f, 0.0f};              ///< px/s²
    f32  turbulence = 0.0f;                   ///< px/s² de amplitude
    f32  turbulenceScale = 1.0f;              ///< 1 = uma ondulação por 200 px
    f32  turbulenceSpeed = 1.0f;              ///< multiplica o tempo
    f32  vortex = 0.0f;                       ///< graus/s em torno do emissor
    f32  attractor = 0.0f;                    ///< mola para o emissor; <0 = repulsor

    // --- Rastro --------------------------------------------------------------
    f32  trailLength = 0.0f;                  ///< segundos de rastro (Streak)
    f32  trailTaper = 1.0f;                   ///< 0 = largura constante

    // --- Aux (partículas secundárias) ---------------------------------------
    u32  auxCount = 0;                        ///< 0 = desligado
    f32  auxAt = 0.6f;                        ///< fração da vida em que nascem
    f32  auxLife = 0.5f, auxSpeed = 120.0f, auxSize = 4.0f, auxSpread = 180.0f;
    Vec4 auxColor{1.0f, 0.7f, 0.3f, 1.0f};

    // --- Colisão -------------------------------------------------------------
    u32  collision = 0;                       ///< ParticleCollision
    f32  collisionY = 0.0f;                   ///< plano em Y (px da camada)
    f32  collisionBounce = 0.4f;              ///< 0 = gruda, 1 = quica igual

    // --- Render --------------------------------------------------------------
    u32  maxParticles = 10000;
    u32  blendMode = 1;                       ///< aditivo por padrão
    bool collideEnvironment = false;

    // --- 8.2 (v21) -------------------------------------------------------------
    u32  emitterSpace = 0;                    ///< 0 = local (anda com a camada), 1 = mundo (fica onde nasceu)
    u32  emitFrom = 1;                        ///< camada/malha: 0 vértices, 1 superfície, 2 bordas/arestas
    u64  emitterSource = 0;                   ///< LayerId (pack) da camada que emite (Layer/Text/Path/Mesh)
    u64  textureAsset = 0;                    ///< AssetId (pack) da imagem da partícula (Texture)
    u64  meshSource = 0;                      ///< LayerId (pack) da camada de modelo 3D (partícula Mesh)
    f32  auxProbability = 1.0f;               ///< 0..1: chance de cada primária gerar o aux
    f32  trailWidth = 1.0f;                   ///< × tamanho da partícula
    f32  trailOpacity = 1.0f;
    f32  sizeRandom = 0.0f, opacityRandom = 0.0f, colorRandom = 0.0f;   ///< ±fração, por partícula
    Vec3 collisionCenter{0.0f, 0.0f, 0.0f};   ///< esfera/caixa (px, a partir do centro do emissor)
    f32  collisionRadius = 100.0f;
    Vec3 collisionBox{200.0f, 200.0f, 200.0f};
    f32  meshScale = 1.0f;
    bool meshLit = true;                      ///< partícula de malha com PBR/luzes da cena

    /// Ao longo da vida (0 pontos = as pontas início/fim de cima). Cor: (posição
    /// 0..1, r, g, b) sRGB reta; tamanho e opacidade: (posição 0..1, multiplicador).
    static constexpr u32 kMaxLifeStops = 8;
    u32  colorStopCount = 0;
    Vec4 colorStops[kMaxLifeStops]{};
    u32  sizeCurveCount = 0;
    Vec2 sizeCurve[kMaxLifeStops]{};
    u32  opacityCurveCount = 0;
    Vec2 opacityCurve[kMaxLifeStops]{};

};

enum class PrecompControl : u8 { Text, Color, Opacity };

struct PrecompControlValue {
    LayerId target{};
    PrecompControl kind = PrecompControl::Text;
    std::string text;
    Vec4 rgba{};
};

struct CompositionRef {
    CompositionId composition{};
    bool          collapsed = false;   ///< exibição colapsada na timeline
    /// A câmera da composição de fora alcança as camadas 3D de dentro do grupo
    /// (o grupo não vira um "quadro" chapado: a cena atravessa). Só vale com o
    /// grupo do mesmo tamanho da composição e uma câmera ativa lá fora.
    bool          cameraPassThrough = false;
    std::vector<PrecompControlValue> overrides;
};

/// Etiquetas de cor: 0 = nenhuma + as 12 cores da paleta da UI (4 bits nas
/// flags da linha da timeline).
inline constexpr u8 kLayerLabelCount = 13;

/// RIG 2D (personagem desenhado): uma junta do esqueleto. O osso é o trecho
/// pai → junta; a ROTAÇÃO do osso (graus, 0 = montagem) é a trilha
/// `TrackProperty::RigBone` com `effectParamIndex = id` desta junta e gira em
/// volta da junta pai, levando todos os descendentes junto.
struct RigJoint {
    u32  id = 0;                   ///< estável (é a chave da trilha)
    u32  parent = kInvalidIndex;   ///< id da junta pai; kInvalidIndex = raiz
    Vec2 pos{0.0f, 0.0f};          ///< posição de MONTAGEM, px da imagem
    // --- 20/12/2026 (criador de Ossos; seção Bones2D do arquivo) -------------
    /// Nome dado pela pessoa (vazio = "Osso N" na interface).
    std::string name;
    /// Rotação do osso SEM keyframe (graus): vale enquanto a trilha RigBone
    /// dele não tem chave nenhuma.
    f32  angle = 0.0f;
    /// Só raiz: deslocamento sem keyframe (px da camada). Com chave, as
    /// trilhas RigBone de `effectIndex` rig::kRootX / rig::kRootY mandam.
    Vec2 move{0.0f, 0.0f};

    [[nodiscard]] bool operator==(const RigJoint&) const noexcept = default;
};

/// O esqueleto de uma camada de imagem. Com 2 juntas ou mais, a imagem é
/// deformada por uma malha presa aos ossos (timeline/Rig.hpp); sem ossos, a
/// camada desenha como sempre.
struct RigData {
    std::vector<RigJoint> joints;
    u32 nextJointId = 0;
    /// 20/12/2026: raio de influência dos ossos na pele (px da camada): a
    /// faixa em que dois ossos vizinhos se misturam. 0 = automático (5 % do
    /// lado maior).
    f32 influence = 0.0f;

    [[nodiscard]] bool active() const noexcept { return joints.size() >= 2; }
    [[nodiscard]] bool operator==(const RigData&) const noexcept = default;
};

/// Marca: na régua da composição (`Composition::markers`) ou numa camada
/// (`Layer::markers`, em tempo LOCAL, o mesmo relógio dos keyframes: a marca
/// anda junto quando a camada anda). `kind` 0 = marca da pessoa, 1 = batida
/// detectada (substituída em bloco quando a detecção roda de novo).
struct Marker {
    FrameIndex  frame{0};
    u32         color = 0xFFF7C34Fu;   ///< RGBA8 sRGB (r no byte baixo)
    u32         kind = 0;
    std::string label;
    // --- v67 (AE timeline) ------------------------------------------------------
    /// Duração em quadros (0 = marca de um instante, como sempre foi).
    i64         duration = 0;
    /// Comentário livre (o "comment" do AE). O `label` continua o nome curto
    /// que a régua desenha.
    std::string comment;
};
inline constexpr u32 kMarkerManual = 0;
inline constexpr u32 kMarkerBeat = 1;
/// Limites de uma marca editada pela interface.
inline constexpr i64 kMaxMarkerDuration = i64{1} << 30;
inline constexpr usize kMaxMarkerText = 4096;

/// 1.1.1 Motion Sculpt: uma gravação aplicada. `options` são as do
/// Engine::motion_sculpt, com o quadro inicial LOCAL da camada em options[0]
/// (a camada pode andar na timeline depois).
struct MotionSculptTake {
    static constexpr u32 kOptions = 13;
    std::vector<f64> samples;            ///< t (s), parent-space x/y or Scene 3D orbit angles
    std::array<f64, kOptions> options{};
};

struct Layer {
    LayerKind kind = LayerKind::Unknown;
    std::string name;
    /// 18/12/2026 (otimização geral): marca da última edição que mexeu SÓ nesta
    /// camada (contador global do motor, nunca repete; não vai para o arquivo).
    /// O renderer guarda o resultado dos efeitos de camadas que não mudaram.
    u64 renderEpoch = 0;

    // --- Tempo ---------------------------------------------------------------
    FrameIndex start{0};
    FrameIndex end{0};
    FrameIndex offset{0};      ///< deslocamento do conteúdo dentro do tempo da layer

    /// Time remap: curva própria, separada dos tracks de transform, porque a
    /// avaliação dela acontece ANTES de tudo (decide qual frame decodificar).
    Track timeRemap;
    bool  timeRemapEnabled = false;
    // Recovery metadata for pre-canonical remap tracks. Never evaluated or shown
    // as active keyframes; copied with the layer/history and persisted losslessly.
    std::vector<Track> timeRemapLegacyTracks;
    bool timeRemapLegacyMigrated = false;

    /// Velocidade do conteúdo (quadros da fonte por quadro da timeline).
    /// 0 = quadro congelado. `reversed` toca do ponto de saída para o de
    /// entrada. `offset` continua sendo o ponto de entrada na fonte.
    f32   speed = 1.0f;
    bool  reversed = false;
    /// 0.4.6 (v53): REPETIR o vídeo além do fim da fonte (volta ao começo) em
    /// vez de congelar no último quadro.
    bool  loopMedia = false;
    /// 0.4.6 (v53): tangentes espaciais dos keyframes de posição (o caminho de
    /// movimento curvo; timeline/SpatialPath.hpp). Vazio = caminho reto.
    std::vector<SpatialTangent> positionTangents;
    /// Manter o tom do áudio quando o tempo da fonte não anda a 1× (velocidade,
    /// curva de remapeamento): o som segue a MESMA posição da fonte, mas em
    /// grãos tocados na velocidade natural — sem voz de esquilo nem de monstro.
    /// Desligado (padrão e projetos antigos) = reamostra, o tom acompanha.
    bool  keepPitch = false;
    /// Desfoque de movimento desta camada (a composição define o obturador).
    bool  motionBlur = false;
    /// Vídeo fora da grade da fonte (câmera lenta, velocidade quebrada):
    /// 0 = quadro mais próximo (repete), 1 = mistura dos dois quadros vizinhos
    /// da fonte pelo tempo entre eles, 2 = movimento de pixels (optical flow:
    /// o quadro intermediário é deformado pelo fluxo entre os dois).
    u8    frameBlend = 0;
    /// Desfoque pelo movimento do PRÓPRIO vídeo (vetores do optical flow, à
    /// la RSMB): 0 desligado; 1 = o obturador da composição. Borra o que se
    /// mexe dentro do quadro, não o transform da camada.
    f32   vectorBlur = 0.0f;
    /// Transições de entrada/saída (avaliadas no render, não viram keyframes):
    /// 0 nenhuma, 1 dissolver, 2 deslizar para cima, 3 deslizar da esquerda,
    /// 4 zoom, 5 girar. Duração em quadros.
    u16   transitionIn = 0, transitionOut = 0; // 16+ identifies a cut catalog preset
    u32   transitionInFrames = 0, transitionOutFrames = 0;
    /// Catalog transition owned by an adjustment layer at a cut.
    LayerId cutOutgoing{}, cutIncoming{};
    u16   cutPreset = 0;
    u32   cutFrames = 0;   ///< requested duration for the longer side, before clamping
    u32   cutOutFrames = 0, cutInFrames = 0;
    /// Eco (rastro do movimento, operador "somar"): cópias em t − i·atraso com
    /// peso queda^i. RGB no tempo: vermelho em t, verde em t − d, azul em t − 2d.
    u32   echoCount = 0;
    f32   echoDelay = 2.0f;      ///< quadros
    f32   echoDecay = 0.6f;
    f32   rgbDelay = 0.0f;       ///< quadros (0 = desligado)

    // --- Hierarquia e composição --------------------------------------------
    LayerId  parent{};
    /// 0.5.2 "Prender a um osso": com o pai sendo um modelo 3D, a camada segue
    /// a junta deste nó dele (posição e giro do osso no instante, sem a escala
    /// do arquivo) — ex. partículas na mão de um personagem animado. −1 = segue
    /// o modelo inteiro (o vínculo comum). Trocar de pai solta o osso.
    i32      parentBone = -1;
    // Bind-space compensation for 3D parenting. A rotated nonuniform scale
    // cannot be represented by Euler rotation + diagonal scale without loss.
    // Keep it separate from editable/animated TRS, including after unlinking.
    Mat4     parentBasis = Mat4::identity();
    bool     hasParentBasis = false;
    u32      zOrder = 0;       ///< posição vertical; maior = na frente
    BlendMode blendMode = BlendMode::Normal;
    bool     visible = true;
    bool     locked  = false;
    /// Solo: com QUALQUER camada em solo, o preview só desenha as que estão
    /// (o áudio já seguia a mesma chave). O export ignora o solo.
    bool     solo    = false;
    /// A LINHA da timeline a que este trecho pertence. Não é o `zOrder`: ele é
    /// derivado da ordem de desenho (cada camada tem o seu, sempre único) e
    /// dois trechos da mesma linha continuam sendo duas camadas.
    ///
    /// Trechos da mesma linha são o que a pessoa vê lado a lado numa faixa. O
    /// split dá aos dois pedaços a MESMA linha (a cópia herda este número), e
    /// é por ele que o ripple magnético anda: aparar e apagar mexem só nos
    /// vizinhos de `trackId`, nunca em quem está em outra linha.
    u32      trackId = 0;
    /// Só da leitura: a faixa A da Edição antiga onde o áudio deste vídeo tocava.
    u32      audioTrackId = 0;
    /// O áudio já virou um clipe próprio ("Separar áudio").
    bool     audioUnlinked = false;
    /// O som desta camada depois de "Remover ruído" e "Melhorar voz": um WAV na
    /// mesma régua de tempo da fonte (EngineAudioClean.cpp). Só vale enquanto a
    /// fonte for a mesma; quem decide é `layer_sound` (Project.hpp).
    struct CleanSound {
        AssetId asset{}, of{};
        f32 denoise = 0.0f, voice = 0.0f;   ///< 0..1, o que foi pedido
    } cleanSound;
    /// "S" de uma faixa de som (Aurea PC): só o som obedece, a imagem não some.
    /// É da sessão: não vai para o arquivo.
    bool     soundSolo = false;
    /// LINHA MAGNÉTICA: os cortes desta camada se comportam como uma faixa de
    /// montagem de vídeo, não como uma camada solta no tempo.
    ///
    ///   - aparar o começo ou o fim puxa o que vem depois NA MESMA LINHA;
    ///   - apagar o trecho fecha o buraco, também só na linha;
    ///   - nada disso toca em quem está em outra linha (texto, overlay, 3D).
    ///
    /// É o que separa EDIÇÃO (trechos em sequência numa faixa) de COMPOSIÇÃO
    /// (camadas empilhadas). Nasce ligado quando o modo Edição da composição
    /// está ligado, e cada camada pode discordar depois.
    bool     magneticTrack = false;
    bool     threeD  = false;  ///< participa da cena 3D da composição
    bool     force2D = false;  ///< explicit 3D toggle off; retain dormant spatial tracks
    /// "Aceita luzes" (o Accepts Lights do After Effects): camada 2D no espaço
    /// 3D recebe as luzes da composição. Desligado por padrão — projeto do
    /// build 2138 (as luzes eram só para os modelos) abre com as imagens,
    /// vídeos, textos e formas exatamente como antes. Gravado na v45.
    bool     acceptsLights = false;
    /// Efeitos de imagem num modelo / texto 3D / forma 3D valem sobre o
    /// resultado 3D (cena própria). Projeto anterior à v46 abre DESLIGADO:
    /// ali esses efeitos eram ignorados e o modelo ordenava a profundidade
    /// com os vizinhos — o projeto fica exatamente como era. Camada nova e
    /// efeito adicionado agora ligam. Gravado na v46.
    bool     modelEffects = true;
    /// Camada de ajuste: não desenha conteúdo próprio; os efeitos dela valem
    /// para a composição de TUDO o que está abaixo (no trecho de tempo dela),
    /// no quadro inteiro, misturados pela opacidade da camada.
    bool     adjustment = false;
    /// Camadas afetadas pelo ajuste: 0 = todas abaixo, 1 = só a camada logo
    /// abaixo (um grupo conta como UMA camada: o ajuste vale só para ele),
    /// 2 = só as camadas de `adjustmentTargets` que estão abaixo dele (a
    /// lista marcada do app antigo; cada uma recebe os efeitos sozinha).
    u8       adjustmentScope = 0;
    std::vector<LayerId> adjustmentTargets;
    /// Guia: aparece no preview do editor e nunca sai no export.
    bool     guide = false;
    /// Etiqueta de cor da camada (0 = nenhuma; 1..kLayerLabelCount-1 = paleta
    /// fixa da UI). Só organização: não muda o render.
    u8       label = 0;
    /// Track matte: camada cujo alfa/luma recorta esta (inválido = nenhuma).
    /// A matte deixa de ser desenhada por conta própria enquanto é usada.
    LayerId   matteSource{};
    MatteMode matteMode = MatteMode::None;
    /// MÁSCARA DE RECORTE ("Criar/Liberar máscara de recorte"): esta camada só
    /// aparece onde a camada ABAIXO dela tem alfa. "Abaixo" é a anterior em
    /// `Composition::order()` (a ordem de desenho), não a linha (`trackId`).
    /// Camadas recortadas seguidas formam uma cadeia sobre a mesma base. As
    /// regras que mantêm as cadeias coerentes moram em `enforce_clip_chains`
    /// (Composition.hpp). Gravado na v48; projeto anterior abre desligado.
    bool      clipToBelow = false;
    /// PRESERVAR TRANSPARÊNCIA (o T do AE): a camada só pinta onde a pilha já
    /// composta ABAIXO dela tem alfa, e o alfa do resultado é o dessa pilha
    /// (source-atop). Diferente do `clipToBelow`, vale contra tudo o que está
    /// abaixo, não só a camada logo abaixo. Gravado na v65; padrão desligado.
    bool      preserveTransparency = false;
    /// TÍMIDA (o Shy do AE): com `Composition::hide_shy()` ligado, a timeline
    /// não mostra a camada. Só organização: o quadro não muda. Gravado na v65.
    bool      shy = false;
    /// QUALIDADE (o Quality switch do AE), só na prévia: 0 Melhor, 1 Rascunho
    /// (densidade menor, amostra por vizinho, sem os efeitos pesados), 2 Arame
    /// (só o contorno da caixa da camada). O export sai sempre em Melhor.
    /// `sampling` (vale em Melhor, prévia e export): 0 bilinear, 1 bicúbica.
    /// Gravado na v74; projeto anterior abre Melhor/bilinear.
    u8        quality = 0;
    u8        sampling = 0;
    /// MARCAS DA CAMADA (layer markers do AE), em ordem de quadro LOCAL, no
    /// máximo uma por quadro. Andam com a camada (mover/aparar não muda o
    /// quadro local); `thisLayer.marker` nas expressões. Gravado na v67.
    std::vector<Marker> markers;
    /// AE animation (v68): AUTO-ORIENTAR (o Auto-Orient do AE). 0 desligado;
    /// 1 ao longo do caminho (o eixo X da camada segue a tangente do caminho
    /// de movimento, somado à rotação); 2 para a câmera (camada 3D de frente
    /// para a câmera ativa). Aplicado na matriz da camada (timeline/LayerWorld).
    u8        autoOrient = 0;
    /// 1.1.1 MOTION SCULPT: as gravações aplicadas (o gesto e os ajustes) para
    /// reabrir e ajustar depois. [0] = a gravação inteira; depois, na ordem, os
    /// trechos regravados por cima. Compartilhado e imutável: o desfazer copia
    /// a camada inteira e o gesto (até 60 s de amostras) não precisa ir junto.
    std::shared_ptr<const std::vector<MotionSculptTake>> sculptTakes;

    // --- Conteúdo ------------------------------------------------------------
    AssetId source{};              ///< vídeo, imagem, áudio ou modelo
    CompositionRef nested{};       ///< quando kind == Composition
    u8 precompExposed = 0;         ///< static child properties published to instances
    std::shared_ptr<const tracking::CameraTrackData> cameraTrack;
    std::shared_ptr<const tracking::MotionTrackData> motionTrack;
    u32 motionTrackEffect = kInvalidIndex;
    // Generated camera/anchors retain their source id through undo and reload.
    LayerId cameraTrackSource{};
    u64 cameraTrackKey = 0;

    // --- Universal -----------------------------------------------------------
    Transform transform;
    TrackSet  tracks;

    std::vector<EffectInstance> effects;
    std::vector<Mask>   masks;
    /// Composição ← caminho da máscara ao fixá-la. Sem valor, segue a camada.
    std::optional<Mat4> maskOnComposition;
    /// Lote M: vértices de caminhos vetoriais que seguem outra camada e a
    /// posição desta camada vinda de um caminho (timeline/PathRig.hpp).
    std::vector<VectorPathDriver> vectorDrivers;
    PathFollow          pathFollow;
    /// Animadores de camada (entrada/saída/wiggle), em qualquer tipo de camada.
    std::vector<LayerAnimator> layerAnimators;
    /// Rig 2D (só camada de imagem): juntas + ossos; a pose mora nas trilhas.
    RigData rig;

    // --- Específico de tipo --------------------------------------------------
    TextData      text;
    std::vector<text::CaptionSegment> captions;
    text::CaptionOptions captionOptions;
    ShapeData     shape;
    CameraData    camera;
    LightData     light;
    Model3DData   model;
    ParticleData  particles;

    // --- Áudio (também presente em layers de vídeo com trilha) ---------------
    f32  gain     = 1.0f;
    f32  pan      = 0.0f;
    bool muted    = false;
    FrameIndex fadeIn{0};
    FrameIndex fadeOut{0};

    /// Chave de cache desta layer no frame atual: combina transform avaliado,
    /// efeitos ativos e fonte. Se não muda de um frame para o outro, o
    /// compositor reaproveita o resultado anterior em vez de recompor.
    u64  cacheKey = 0;

    /// Índice estável de desenho, preenchido pelo avaliador. Ordena o desenho
    /// sem depender do zOrder (que pode estar desatualizado durante um arrasto).
    u32  drawIndex = 0;

    // --- Consultas -----------------------------------------------------------

    [[nodiscard]] bool contains_time(FrameIndex t) const noexcept {
        return t >= start && t < end;
    }
    [[nodiscard]] FrameIndex duration() const noexcept { return FrameIndex{end.value - start.value}; }
    [[nodiscard]] bool animated() const noexcept {
        if (tracks.has_animation() || timeRemapEnabled) return true;
        for (const EffectInstance& effect : effects)
            for (const MeshWarpData& mesh : effect.meshes)
                if (mesh.keys.size() > 1) return true;
        return false;
    }

    /// Instante da FONTE (em quadros da composição, fracionário) que toca no
    /// frame `timelineTime` da timeline: ponto de entrada + tempo decorrido ×
    /// velocidade (de trás para a frente se `reversed`; parado se velocidade
    /// 0). É a ÚNICA função de tempo da fonte — vídeo, miniatura e áudio usam
    /// esta mesma conta.
    [[nodiscard]] f64 source_frame(FrameIndex timelineTime) const noexcept {
        return source_frame_f(static_cast<f64>(timelineTime.value));
    }

    /// `source_frame` num instante fracionário da timeline (áudio amostra a
    /// amostra). Com o remapeamento ligado, a curva manda: o VALOR da trilha é
    /// o quadro da fonte, avaliado no instante fracionário (a curva entre os
    /// quadros, não uma poligonal: bug B2 do gap_system). Nos quadros inteiros
    /// é o mesmo valor de `timeRemap.sample`, então o seek cai no mesmo quadro.
    [[nodiscard]] f64 source_frame_f(f64 timelineTime) const noexcept {
        if (timeRemapEnabled && !timeRemap.keys.empty()) {
            const f64 local = timelineTime - static_cast<f64>(start.value) + static_cast<f64>(offset.value);
            const f64 whole = std::floor(local);
            if (local == whole) return timeRemap.sample(FrameIndex{static_cast<i64>(whole)});
            return timeRemap.sample_f(local);
        }
        if (const Track* st = speed_track()) {
            // Velocidade com keyframes: a fonte anda a INTEGRAL da velocidade
            // desde a entrada (keyframes no tempo local, como os de transform).
            const f64 l0 = static_cast<f64>(offset.value);
            const f64 lt = timelineTime - static_cast<f64>(start.value) + l0;
            // B8: com velocidade negativa a integral pode voltar além da
            // entrada; antes do quadro 0 da fonte não há imagem (fica nele).
            // Só velocidade negativa chega abaixo de min(0, entrada): com as
            // positivas de sempre o resultado é o mesmo de antes.
            const f64 floor0 = std::min(0.0, l0);
            const f64 at = reversed ? l0 + static_cast<f64>(end.value - 1) - timelineTime : lt;
            return std::max(floor0, l0 + speed_integral(*st, at) - speed_integral(*st, l0));
        }
        const f64 elapsed = reversed ? static_cast<f64>(end.value - 1) - timelineTime
                                     : timelineTime - static_cast<f64>(start.value);
        return static_cast<f64>(offset.value) + elapsed * static_cast<f64>(speed);
    }

    /// Trilha de velocidade com keyframe (nula = a velocidade parada `speed`).
    /// Com a curva de tempo ligada, ela manda e a velocidade não conta.
    [[nodiscard]] const Track* speed_track() const noexcept {
        if (timeRemapEnabled && !timeRemap.keys.empty()) return nullptr;
        const Track* t = tracks.find(TrackProperty::Speed);
        return t && !t->keys.empty() ? t : nullptr;
    }
    /// O tempo da fonte não é uma reta (curva de tempo ou velocidade animada):
    /// áudio, forma de onda e cortes usam a conta quadro a quadro.
    [[nodiscard]] bool source_time_varies() const noexcept {
        return (timeRemapEnabled && !timeRemap.keys.empty()) || speed_track() != nullptr;
    }
    /// Velocidade efetiva no instante `timelineTime` (a animada, se houver).
    [[nodiscard]] f32 speed_at(FrameIndex timelineTime) const noexcept {
        if (const Track* st = speed_track())
            return static_cast<f32>(speed_value(*st, static_cast<f64>(local_time(timelineTime).value)));
        return speed;
    }

    /// Velocidade do trecho a→b num instante LOCAL fracionário: a mesma curva
    /// dos keyframes (easing do trecho), presa em [−16, 16] (0 = parado).
    /// B8: negativa = a fonte anda para TRÁS dentro da rampa (o reverso do AE
    /// dentro de uma rampa com keys); a fonte nunca passa do quadro 0.
    [[nodiscard]] static f64 speed_segment(const Keyframe& a, const Keyframe& b, f64 local) noexcept {
        auto clampv = [](f64 v) { return std::isfinite(v) ? std::clamp(v, -16.0, 16.0) : 1.0; };
        const f64 span = static_cast<f64>(b.time.value - a.time.value);
        if (a.interp == Interpolation::Hold || span <= 0.0) return clampv(a.value);
        const f32 u = static_cast<f32>(std::clamp((local - static_cast<f64>(a.time.value)) / span, 0.0, 1.0));
        return clampv(lerpf(a.value, b.value, keyframe_ease(a, u)));
    }
    [[nodiscard]] static f64 speed_value(const Track& t, f64 local) noexcept {
        const usize n = t.keys.size();
        auto clampv = [](f64 v) { return std::isfinite(v) ? std::clamp(v, -16.0, 16.0) : 1.0; };
        if (n == 0) return clampv(t.staticValue);
        if (n == 1 || local <= static_cast<f64>(t.keys[0].time.value)) return clampv(t.keys[0].value);
        if (local >= static_cast<f64>(t.keys[n - 1].time.value)) return clampv(t.keys[n - 1].value);
        usize i = 0;
        while (i + 1 < n && static_cast<f64>(t.keys[i + 1].time.value) <= local) ++i;
        return speed_segment(t.keys[i], t.keys[i + 1], local);
    }

    /// ∫ velocidade dτ do primeiro keyframe até `local` (negativo antes dele).
    /// Antes do primeiro e depois do último a velocidade é a da ponta (reta
    /// exata); entre keyframes, linear = trapézio exato, o resto Simpson com 32
    /// passos por trecho (o easing mais torto erra muito abaixo de um quadro).
    [[nodiscard]] static f64 speed_integral(const Track& t, f64 local) noexcept {
        const usize n = t.keys.size();
        if (n == 0) return local * speed_value(t, local);
        const f64 t0 = static_cast<f64>(t.keys[0].time.value);
        if (n == 1 || local <= t0) return (local - t0) * speed_value(t, t0);
        auto piece = [](const Keyframe& a, const Keyframe& b, f64 x) {
            const f64 ta = static_cast<f64>(a.time.value);
            const f64 w = x - ta;
            if (w <= 0.0) return 0.0;
            const f64 va = speed_segment(a, b, ta), vx = speed_segment(a, b, x);
            if (a.interp == Interpolation::Hold) return w * va;
            if (a.interp == Interpolation::Linear) return w * 0.5 * (va + vx);
            constexpr int kSteps = 32;
            const f64 h = w / kSteps;
            f64 sum = va + vx;
            for (int k = 1; k < kSteps; ++k) sum += (k & 1 ? 4.0 : 2.0) * speed_segment(a, b, ta + h * k);
            return sum * h / 3.0;
        };
        f64 acc = 0.0;
        for (usize i = 0; i + 1 < n; ++i) {
            const Keyframe& a = t.keys[i];
            const Keyframe& b = t.keys[i + 1];
            const f64 tb = static_cast<f64>(b.time.value);
            if (local <= tb) return acc + piece(a, b, local);
            acc += piece(a, b, tb);
        }
        const f64 tn = static_cast<f64>(t.keys[n - 1].time.value);
        return acc + (local - tn) * speed_value(t, tn);
    }

    /// Source distance traversed during a centered shutter, in composition
    /// frames. Sampling both halves preserves motion at a direction reversal;
    /// a frozen remap produces zero regardless of the clip's stored speed.
    [[nodiscard]] f64 source_shutter_travel(f64 timelineTime, f64 shutterFrames) const noexcept {
        if (!std::isfinite(timelineTime) || !std::isfinite(shutterFrames) || shutterFrames <= 0.0) return 0.0;
        const f64 center = source_frame_f(timelineTime);
        const f64 before = source_frame_f(timelineTime - shutterFrames * 0.5);
        const f64 after = source_frame_f(timelineTime + shutterFrames * 0.5);
        const f64 travel = std::fabs(center - before) + std::fabs(after - center);
        return std::isfinite(travel) ? travel : 0.0;
    }

    /// Tempo dentro da layer (0 = primeiro frame dela).
    [[nodiscard]] FrameIndex local_time(FrameIndex timelineTime) const noexcept {
        return FrameIndex{timelineTime.value - start.value + offset.value};
    }
    [[nodiscard]] FrameIndex timeline_time(FrameIndex localTime) const noexcept {
        return FrameIndex{localTime.value + start.value - offset.value};
    }

    [[nodiscard]] Mask* find_mask(MaskId id) noexcept {
        for (auto& m : masks) if (m.id == id.index) return &m;
        return nullptr;
    }
    [[nodiscard]] EffectInstance* find_effect(EffectId id) noexcept {
        for (auto& e : effects) if (e.id == id.index) return &e;
        return nullptr;
    }
    [[nodiscard]] u32 effect_index(EffectId id) const noexcept {
        for (u32 i = 0; i < effects.size(); ++i) if (effects[i].id == id.index) return i;
        return kInvalidIndex;
    }

    /// Próximo id local livre. Contadores ficam na layer, não num global, para
    /// que duplicar uma layer produza ids determinísticos e o projeto continue
    /// comparável byte a byte.
    u32 nextEffectId = 0;
    u32 nextMaskId   = 0;

    [[nodiscard]] u32 alloc_effect_id() noexcept { return nextEffectId++; }
    [[nodiscard]] u32 alloc_mask_id() noexcept { return nextMaskId++; }

    // --- Ambiente por objeto (v22, Fase 9) -------------------------------------
    //
    // Cada objeto 3D escolhe de ONDE vem a luz do ambiente: a do projeto
    // (`EnvironmentSource::Scene`) ou a PRÓPRIA (`Custom`). O estado é deste
    // objeto; os MAPAS na GPU são compartilhados por asset — dois objetos com o
    // mesmo HDRI usam a mesma textura, e mudar um não mexe no outro.
    enum class EnvironmentSource : u32 { Scene = 0, Custom = 1 };
    u32  environmentSource = static_cast<u32>(EnvironmentSource::Scene);
    u64  environmentAsset = 0;                ///< AssetId (pack) do HDRI deste objeto
    f32  environmentIntensity = 1.0f;
    f32  environmentExposure = 1.0f;
    f32  environmentRotation = 0.0f;          ///< graus
    bool environmentBackground = false;       ///< mostra o HDRI como fundo deste objeto
    /// ALTURA DA LUZ (v85): inclina o ambiente próprio em torno do eixo X da
    /// câmera, em graus (+ = a luz sobe). 0 = o de sempre (projeto antigo).
    f32  environmentElevation = 0.0f;
};

/// LUZ DO OBJETO com keyframe (TrackProperty::ObjectLight): os canais, na
/// ordem do paramIndex — 0 luz e reflexo, 1 giro (°), 2 exposição, 3 altura (°).
inline constexpr u32 kObjectLightParamCount = 4;
/// Valor parado do canal (o da camada; a trilha sem keyframe não muda nada).
[[nodiscard]] inline f32 object_light_static(const Layer& l, u32 p) noexcept {
    return p == 0 ? l.environmentIntensity : p == 1 ? l.environmentRotation
         : p == 2 ? l.environmentExposure : l.environmentElevation;
}
/// A faixa de cada canal: o giro dá voltas (a trilha pode ir de 0 a 720°).
[[nodiscard]] inline f32 object_light_clamp(u32 p, f32 v) noexcept {
    if (!(v == v)) v = p == 0 || p == 2 ? 1.0f : 0.0f;   // NaN
    switch (p) {
        case 0: return v < 0.0f ? 0.0f : v > 20.0f ? 20.0f : v;
        case 1: return v < -3600.0f ? -3600.0f : v > 3600.0f ? 3600.0f : v;
        case 2: return v < 0.05f ? 0.05f : v > 20.0f ? 20.0f : v;
        default: return v < -90.0f ? -90.0f : v > 90.0f ? 90.0f : v;
    }
}

/// TEXTURA DO MATERIAL vinda da timeline (0.3.6): a camada `source` pode
/// cobrir um material do objeto 3D `target`? Nunca ela mesma (o objeto se
/// desenharia dentro de si), nem o que mora na cena 3D — modelo, câmera, luz
/// ou camada 2D no espaço 3D: o grupo 3D leria a própria saída (ciclo) —,
/// nem o que não tem imagem (som, nulo, ajuste). Pré-composição pode: ela
/// desenha num alvo próprio, antes da composição que a usa.
[[nodiscard]] inline bool material_texture_source_ok(LayerId target, LayerId source, const Layer& src) noexcept {
    if (!source.valid() || source == target) return false;
    if (src.threeD || src.adjustment) return false;
    switch (src.kind) {
        case LayerKind::Video: case LayerKind::Image: case LayerKind::Text: case LayerKind::Shape:
        case LayerKind::ParticleSystem: case LayerKind::Composition:
            return true;
        default:
            return false;
    }
}

/// TEMPO DO CLIPE do modelo 3D (s, dentro do clipe de `clipDuration` s) no
/// instante LOCAL `localFrames` da camada (quadros; fracionário nos
/// sub-quadros do desfoque de movimento). A regra única de prévia, export,
/// rig e câmera do arquivo:
///  - EVOLUÇÃO (v75): com keyframe na trilha TrackProperty::ModelAnimProgress,
///    ou com o valor parado `animProgress` ≥ 0, o clipe vai para essa fração
///    (0..1, presa) da duração — sem laço; quem anima é o keyframe.
///  - Senão (o padrão, e todo projeto antigo): toca com o tempo da camada ×
///    `timeScale`, em laço (o mesmo cálculo de scene3d::clip_time) ou, com
///    `animLoop` desligado, parado no começo/fim do clipe.
///  - v76, tocando sozinho: a VELOCIDADE com keyframe (TrackProperty::
///    ModelAnimSpeed) vira a integral dela; COMEÇAR EM soma `animStart` × a
///    duração; IDA E VOLTA dobra o laço e volta; DE TRÁS PARA FRENTE espelha
///    no fim. Nada disso ligado = exatamente a conta de antes.
[[nodiscard]] inline f32 model_clip_seconds(const Layer& l, f32 clipDuration, f64 localFrames, f64 fps) noexcept {
    if (!(clipDuration > 0.0f) || !std::isfinite(clipDuration) || !std::isfinite(localFrames)) return 0.0f;
    const f64 d = clipDuration;
    f32 progress = l.model.animProgress;
    if (const Track* track = l.tracks.find(TrackProperty::ModelAnimProgress); track && track->driven())
        progress = track->value_or_f(localFrames, progress);
    if (std::isfinite(progress) && progress >= 0.0f)
        return static_cast<f32>(std::clamp(static_cast<f64>(progress), 0.0, 1.0) * d);
    const f64 rate = fps > 0.0 ? fps : 30.0;
    f64 seconds = localFrames / rate * static_cast<f64>(l.model.timeScale);
    if (const Track* speed = l.tracks.find(TrackProperty::ModelAnimSpeed); speed && !speed->keys.empty())
        seconds = (Layer::speed_integral(*speed, localFrames) - Layer::speed_integral(*speed, 0.0)) / rate;
    if (l.model.animStart > 0.0f && std::isfinite(l.model.animStart))
        seconds += std::clamp(static_cast<f64>(l.model.animStart), 0.0, 1.0) * d;
    if (!std::isfinite(seconds)) return 0.0f;
    const bool pingPong = l.model.animPingPong;
    const f64 span = pingPong ? 2.0 * d : d;
    f64 t = 0.0;
    if (!l.model.animLoop) t = std::clamp(seconds, 0.0, span);
    else {
        t = std::fmod(seconds, span);
        if (t < 0.0) t += span;
    }
    if (pingPong && t > d) t = span - t;
    if (l.model.animReverse) t = d - t;
    return static_cast<f32>(std::clamp(t, 0.0, d));
}

/// Os parâmetros da camada de partículas com os keyframes aplicados.
///
/// Cada `ParticleParam` pode ter a própria trilha (`TrackProperty::ParticleParam`,
/// `paramIndex` = o valor do enum). Sem trilha, vale o campo parado — por isso a
/// cópia sai igual à de antes deste controle existir.
[[nodiscard]] inline ParticleData sampled_particles(const Layer& l, FrameIndex local) noexcept {
    ParticleData pd = l.particles;
    auto sample = [&](ParticleParam p, f32 fallback) {
        if (!l.tracks.find(TrackProperty::ParticleParam, kInvalidIndex, static_cast<u32>(p))) return fallback;
        return l.tracks.sample_or(TrackProperty::ParticleParam, local, fallback, kInvalidIndex, static_cast<u32>(p));
    };
    auto count = [&](ParticleParam p, u32 fallback) {
        return static_cast<u32>(std::max(0.0f, std::round(sample(p, static_cast<f32>(fallback)))));
    };
    pd.emitterType = count(ParticleParam::EmitterType, pd.emitterType);
    pd.emitterSize.x = sample(ParticleParam::EmitterWidth, pd.emitterSize.x);
    pd.emitterSize.y = sample(ParticleParam::EmitterHeight, pd.emitterSize.y);
    pd.emitterRadius = sample(ParticleParam::EmitterRadius, pd.emitterRadius);
    pd.emitterRotation = sample(ParticleParam::EmitterRotation, pd.emitterRotation);
    pd.emitterDepth = sample(ParticleParam::EmitterDepth, pd.emitterDepth);
    pd.gridX = count(ParticleParam::GridX, pd.gridX);
    pd.gridY = count(ParticleParam::GridY, pd.gridY);
    pd.emitFill = sample(ParticleParam::EmitFill, pd.emitFill ? 1.0f : 0.0f) > 0.5f;
    pd.emitterOffset.x = sample(ParticleParam::EmitterOffsetX, pd.emitterOffset.x);
    pd.emitterOffset.y = sample(ParticleParam::EmitterOffsetY, pd.emitterOffset.y);
    pd.rate = sample(ParticleParam::Rate, pd.rate);
    pd.burst = count(ParticleParam::Burst, pd.burst);
    pd.lifetime = sample(ParticleParam::Lifetime, pd.lifetime);
    pd.lifeRandom = sample(ParticleParam::LifeRandom, pd.lifeRandom);
    pd.speed = sample(ParticleParam::Speed, pd.speed);
    pd.speedRandom = sample(ParticleParam::SpeedRandom, pd.speedRandom);
    pd.direction = sample(ParticleParam::Direction, pd.direction);
    pd.spread = sample(ParticleParam::Spread, pd.spread);
    pd.inheritVelocity = sample(ParticleParam::InheritVelocity, pd.inheritVelocity);
    pd.seed = count(ParticleParam::Seed, pd.seed);
    pd.particleType = count(ParticleParam::ParticleType, pd.particleType);
    pd.softness = sample(ParticleParam::Softness, pd.softness);
    pd.rotation = sample(ParticleParam::Rotation, pd.rotation);
    pd.rotationRandom = sample(ParticleParam::RotationRandom, pd.rotationRandom);
    pd.spin = sample(ParticleParam::Spin, pd.spin);
    pd.startSize = sample(ParticleParam::StartSize, pd.startSize);
    pd.endSize = sample(ParticleParam::EndSize, pd.endSize);
    pd.startOpacity = sample(ParticleParam::StartOpacity, pd.startOpacity);
    pd.endOpacity = sample(ParticleParam::EndOpacity, pd.endOpacity);
    pd.gravity.x = sample(ParticleParam::GravityX, pd.gravity.x);
    pd.gravity.y = sample(ParticleParam::GravityY, pd.gravity.y);
    pd.gravity.z = sample(ParticleParam::GravityZ, pd.gravity.z);
    pd.drag = sample(ParticleParam::Drag, pd.drag);
    pd.wind.x = sample(ParticleParam::WindX, pd.wind.x);
    pd.wind.y = sample(ParticleParam::WindY, pd.wind.y);
    pd.turbulence = sample(ParticleParam::Turbulence, pd.turbulence);
    pd.turbulenceScale = sample(ParticleParam::TurbulenceScale, pd.turbulenceScale);
    pd.turbulenceSpeed = sample(ParticleParam::TurbulenceSpeed, pd.turbulenceSpeed);
    pd.vortex = sample(ParticleParam::Vortex, pd.vortex);
    pd.attractor = sample(ParticleParam::Attractor, pd.attractor);
    pd.trailLength = sample(ParticleParam::TrailLength, pd.trailLength);
    pd.trailTaper = sample(ParticleParam::TrailTaper, pd.trailTaper);
    pd.auxCount = std::min<u32>(count(ParticleParam::AuxCount, pd.auxCount), 16u);
    pd.auxAt = sample(ParticleParam::AuxAt, pd.auxAt);
    pd.auxLife = sample(ParticleParam::AuxLife, pd.auxLife);
    pd.auxSpeed = sample(ParticleParam::AuxSpeed, pd.auxSpeed);
    pd.auxSize = sample(ParticleParam::AuxSize, pd.auxSize);
    pd.auxSpread = sample(ParticleParam::AuxSpread, pd.auxSpread);
    pd.collision = count(ParticleParam::Collision, pd.collision);
    pd.collisionY = sample(ParticleParam::CollisionY, pd.collisionY);
    pd.collisionBounce = sample(ParticleParam::CollisionBounce, pd.collisionBounce);
    pd.blendMode = count(ParticleParam::BlendMode, pd.blendMode);
    pd.maxParticles = std::max<u32>(1u, count(ParticleParam::MaxParticles, pd.maxParticles));
    pd.emitterSpace = count(ParticleParam::EmitterSpace, pd.emitterSpace);
    pd.emitFrom = count(ParticleParam::EmitFrom, pd.emitFrom);
    pd.auxProbability = sample(ParticleParam::AuxProbability, pd.auxProbability);
    pd.trailWidth = sample(ParticleParam::TrailWidth, pd.trailWidth);
    pd.trailOpacity = sample(ParticleParam::TrailOpacity, pd.trailOpacity);
    pd.sizeRandom = sample(ParticleParam::SizeRandom, pd.sizeRandom);
    pd.opacityRandom = sample(ParticleParam::OpacityRandom, pd.opacityRandom);
    pd.colorRandom = sample(ParticleParam::ColorRandom, pd.colorRandom);
    pd.collisionCenter.x = sample(ParticleParam::CollisionX, pd.collisionCenter.x);
    pd.collisionCenter.z = sample(ParticleParam::CollisionZ, pd.collisionCenter.z);
    pd.collisionRadius = sample(ParticleParam::CollisionRadius, pd.collisionRadius);
    pd.collisionBox.x = sample(ParticleParam::CollisionWidth, pd.collisionBox.x);
    pd.collisionBox.y = sample(ParticleParam::CollisionHeight, pd.collisionBox.y);
    pd.collisionBox.z = sample(ParticleParam::CollisionDepth, pd.collisionBox.z);
    pd.meshScale = sample(ParticleParam::MeshScale, pd.meshScale);
    pd.meshLit = sample(ParticleParam::MeshLit, pd.meshLit ? 1.0f : 0.0f) > 0.5f;
    return pd;
}

/// A ponte dos projetos antigos: Faíscas, Neve e Poeira de luz.
///
/// Os três emitiam SEMPRE de uma caixa — o emissor era o retângulo da camada e
/// o campo `emitterType` nem chegava a ser escrito (ficava no zero). Lido como
/// está, um projeto anterior à v20 reabriria emitindo de um PONTO e a neve
/// viraria um borrifo no centro. Aqui ele volta a ser caixa, que é o que o
/// shader antigo fazia com aquele `emitterSize`.
inline void migrate_legacy_particles(ParticleData& p, u32 timelineVersion) noexcept {
    if (timelineVersion < 20) p.emitterType = static_cast<u32>(ParticleEmitter::Box);
}

} // namespace aurea
