// =============================================================================
//  Aurea / core / Types.hpp
//
//  Tipos básicos do motor. Nada aqui conhece GPU, plataforma ou UI.
//
//  Identificadores são handles de geração (ver Handle.hpp) e não ponteiros:
//  a UI guarda o handle, o motor resolve o ponteiro. Assim uma layer apagada
//  na timeline nunca vira um ponteiro pendurado na UI, e o mesmo id viaja
//  limpo pela bridge JNI / ObjC++.
// =============================================================================
#pragma once

#include "aurea/core/Version.hpp"

#include <cstdint>
#include <cstddef>
#include <compare>
#include <limits>

namespace aurea {

using u8  = std::uint8_t;
using u16 = std::uint16_t;
using u32 = std::uint32_t;
using u64 = std::uint64_t;

using i8  = std::int8_t;
using i16 = std::int16_t;
using i32 = std::int32_t;
using i64 = std::int64_t;

using f32 = float;
using f64 = double;

using usize = std::size_t;

// -----------------------------------------------------------------------------
// Tempo
//
//  O motor inteiro trabalha em dois relógios distintos e nunca os mistura:
//
//    FrameIndex  — posição discreta em uma grade de frames. É o que a timeline
//                  guarda, o que o cache usa como chave e o que o export
//                  percorre. Inteiro, exato, sem drift.
//
//    TickNs      — nanossegundos. É o que o master clock de áudio produz e o
//                  que o renderer consulta. Só converte para FrameIndex na
//                  borda, com a taxa da composição em mãos.
//
//  Misturar os dois é a origem clássica de drift A/V. Aqui o compilador ajuda:
//  são tipos distintos, não dois `int64`.
// -----------------------------------------------------------------------------
struct FrameIndex {
    i64 value = 0;
    constexpr FrameIndex() = default;
    constexpr explicit FrameIndex(i64 v) noexcept : value(v) {}
    friend constexpr bool operator==(FrameIndex, FrameIndex) noexcept = default;
    friend constexpr auto operator<=>(FrameIndex, FrameIndex) noexcept = default;
};

struct TickNs {
    i64 value = 0;
    constexpr TickNs() = default;
    constexpr explicit TickNs(i64 v) noexcept : value(v) {}
    friend constexpr bool operator==(TickNs, TickNs) noexcept = default;
    friend constexpr auto operator<=>(TickNs, TickNs) noexcept = default;
};

/// Converte um instante em nanossegundos para o índice de frame da grade.
/// Sempre arredonda para baixo: o frame N cobre [N, N+1).
[[nodiscard]] constexpr FrameIndex frame_at(TickNs t, f64 fps) noexcept {
    if (fps <= 0.0) return FrameIndex{0};
    const f64 seconds = static_cast<f64>(t.value) * 1e-9;
    const f64 frames  = seconds * fps;
    // piso exato sem depender de std::floor em constexpr lento
    const i64 i = static_cast<i64>(frames);
    return FrameIndex{(frames < 0.0 && frames != static_cast<f64>(i)) ? i - 1 : i};
}

/// Instante de início do frame `f`.
///
/// A implementação parece redundante — calcula, converte e depois CONFERE — e é
/// de propósito. A identidade que precisa valer é
///
///     frame_at(tick_at(f, fps), fps) == f
///
/// e ela não sai de graça em ponto flutuante. `f * 1e9 / fps` não é exato: a
/// 29,97 fps o valor calculado pode cair um nanossegundo ANTES do início real
/// do frame, e então `frame_at` devolve `f - 1`. O erro é de um frame, aparece
/// só em algumas taxas, e o sintoma é um frame repetido no meio de um vídeo
/// longo — caro de encontrar e barato de prevenir.
///
/// O laço de correção roda zero ou uma vez na prática; o teto existe para
/// garantir que ele termina mesmo com um `fps` absurdo.
[[nodiscard]] constexpr TickNs tick_at(FrameIndex f, f64 fps) noexcept {
    if (fps <= 0.0) return TickNs{0};
    const f64 seconds = static_cast<f64>(f.value) / fps;
    i64 t = static_cast<i64>(seconds * 1e9 + 0.5);

    for (int guard = 0; guard < 4; ++guard) {
        const FrameIndex back = frame_at(TickNs{t}, fps);
        if (back.value == f.value) break;
        // `t` caiu fora do frame dele: anda um nanossegundo na direção certa.
        t += (back.value < f.value) ? 1 : -1;
    }
    return TickNs{t};
}

/// Duração de um frame em nanossegundos, arredondada.
[[nodiscard]] constexpr TickNs frame_duration(f64 fps) noexcept {
    if (fps <= 0.0) return TickNs{0};
    return TickNs{static_cast<i64>(1e9 / fps + 0.5)};
}

// -----------------------------------------------------------------------------
// Limites
// -----------------------------------------------------------------------------
inline constexpr u32 kInvalidIndex    = std::numeric_limits<u32>::max();
inline constexpr u32 kMaxLayerCount   = 8192;   // por composição
inline constexpr u32 kMaxTrackCount   = 512;    // por layer
inline constexpr u32 kMaxKeyframes    = 1u << 20;
inline constexpr u32 kMaxEffectCount  = 64;     // por layer
inline constexpr u32 kMaxMaskCount    = 32;     // por layer
inline constexpr u32 kMaxNestingDepth = 8;      // composições aninhadas

// -----------------------------------------------------------------------------
// Enums do modelo — declarados aqui porque a serialização, a UI e o renderer
// precisam concordar. Valor numérico é contrato de arquivo .aurea: nunca
// reordene, só acrescente no fim.
// -----------------------------------------------------------------------------
enum class LayerKind : u16 {
    Unknown = 0,
    Video   = 1,
    Image   = 2,
    Audio   = 3,
    Text    = 4,
    Shape   = 5,
    Null    = 6,
    Adjustment = 7,
    Camera  = 8,
    Light   = 9,
    Model3D = 10,
    ParticleSystem = 11,
    Composition = 12,   // composição aninhada (pre-comp)
};

/// Modos de mesclagem. A ORDEM É O VALOR GRAVADO no projeto e o que o shader
/// de blend lê no uniform — um modo novo entra SEMPRE no fim, nunca no meio.
enum class BlendMode : u16 {
    Normal = 0,
    Add, Subtract, Multiply, Screen, Overlay, Darken, Lighten,
    ColorDodge, ColorBurn, HardLight, SoftLight, Difference, Exclusion,
    Hue, Saturation, Color, Luminosity,
    // Bloco do editor antigo (2026-09-27): os quatro que faltavam da lista dele.
    Divide, VividLight, LinearDodge, LinearBurn,
    // Máscara da referência (2026-10-07): a camada não aparece; recorta o
    // que já foi composto ABAIXO dela no mesmo grupo/pré-comp. Mask = Porter-
    // Duff destino-dentro (só fica o que está sob a forma/alfa dela); Exclude
    // = destino-fora (a forma vira um furo no que está embaixo).
    Mask, Exclude,
    // Omega aparência (2026-10-26, P1-5): os cinco que faltavam do catálogo da
    // referência. Fórmulas em shaders/composite/blend.frag (cabeçalho) e a
    // referência independente em tests/test_gpu.cpp (BlendRef).
    DarkerColor,   ///< 24: a cor (inteira) de menor luminância entre fundo e camada
    LighterColor,  ///< 25: a cor (inteira) de maior luminância
    LinearLight,   ///< 26: B + 2S − 1, preso em [0,1]
    PinLight,      ///< 27: S ≤ ½ → min(B, 2S); senão max(B, 2S − 1)
    SoftOverlay,   ///< 28: definição do AUREA (a da referência é [NC]): (1 − 2S)·B² + 2S·B
    // AE compositing (2026-11-10): os dez modos do After Effects que faltavam
    // (o AE é só a especificação de comportamento). Fórmulas no cabeçalho de
    // shaders/composite/blend.frag; referência independente em tests/test_gpu.cpp.
    StencilLuma,        ///< 29: recorta o fundo pela LUMINÂNCIA da camada (o Mask com luma)
    SilhouetteLuma,     ///< 30: fura o fundo pela luminância da camada (o Exclude com luma)
    Dissolve,           ///< 31: cada pixel aparece inteiro ou não, sorteado contra o alfa (padrão fixo)
    DancingDissolve,    ///< 32: o Dissolve com o sorteio refeito a cada quadro
    HardMix,            ///< 33: por canal, 1 se B + S ≥ 1, senão 0
    ClassicColorBurn,   ///< 34: Color Burn antigo: 1 − (1 − B)/S preso, sem os casos de borda
    ClassicColorDodge,  ///< 35: Color Dodge antigo: B/(1 − S) preso, sem os casos de borda
    ClassicDifference,  ///< 36: |B − S| com as cores presas em [0,1] (o novo vale para HDR)
    AlphaAdd,           ///< 37: soma "disjunta": alfa = min(1, αs + αb), cor sem a sobreposição
    LuminescentPremul,  ///< 38: "sobre" pré-multiplicado que guarda a cor acima do alfa (luz)
};
/// O último modo conhecido (leitura de projeto e validação de comando).
inline constexpr BlendMode kLastBlendMode = BlendMode::LuminescentPremul;
static_assert(static_cast<u16>(BlendMode::Exclude) == 23 && static_cast<u16>(BlendMode::SoftOverlay) == 28
                  && static_cast<u16>(BlendMode::LuminescentPremul) == 38,
              "BlendMode é contrato de arquivo: só acrescente no fim");
/// Modos que não pintam cor: o alfa (ou a luma) da camada só recorta o que já
/// foi composto abaixo (Stencil/Silhouette do AE).
[[nodiscard]] constexpr bool blend_is_stencil(BlendMode m) noexcept {
    return m == BlendMode::Mask || m == BlendMode::Exclude || m == BlendMode::StencilLuma || m == BlendMode::SilhouetteLuma;
}
/// Stencil (destino-dentro): fora do quad da camada o fundo some.
[[nodiscard]] constexpr bool blend_keeps_inside_only(BlendMode m) noexcept {
    return m == BlendMode::Mask || m == BlendMode::StencilLuma;
}

enum class Interpolation : u8 {
    Hold = 0,
    Linear,
    Bezier,
    EaseIn,
    EaseOut,
    EaseInOut,
    CustomCurve,
    Bounce,
    Elastic,
    Steps,
    // Gravado no projeto: um tipo novo entra SEMPRE no fim. Um app antigo lê
    // o valor desconhecido como Linear (checked_enum na leitura).
    Overshoot,  ///< "back": passa do valor final e volta (parâmetros em bx1/bx2)
    // 0.4.6: curvas de repetição e aleatórias (parâmetros em bx1/by1/bx2).
    Repeat,     ///< dente de serra: o trecho inteiro N vezes (0→1, 0→1, …)
    PingPong,   ///< vai e volta: 0→1→0→1… em N meias-voltas (ímpar: termina em 1)
    Wave,       ///< onda: o linear com uma senoide de N ciclos por cima
    Random,     ///< degraus aleatórios (fixos por semente), com suavização
    Cyclic,     ///< oscilações suaves entre os valores dos dois keyframes
    // 1.1.x: curva livre (testador: "deixa os gráficos livres"). Os pontos
    // moram na Track (`Track::freeEases`, animation/FreeEase.hpp) e vão para a
    // seção FreeEase do arquivo; bx1..by2 guardam uma bézier aproximada, que é
    // o que um caminho sem a Track (ou um app antigo, que lê Linear) usa.
    FreeCurve,  ///< curva multiponto editável à mão (pontos e alças livres)
    // 1.1.5: quique que dura o trecho INTEIRO (usuário: "I want a looping
    // bounce graph"). Um par de keyframes dá N saltos de mesma duração, sem a
    // pessoa pôr um keyframe por salto. Parâmetros em bx1/by1/bx2 com o
    // marcador em by2 (core/Math.hpp, `bounce_loop_ease`).
    BounceLoop,   ///< N saltos iguais até o fim do trecho (A = saltos, B = altura)
    BounceDecay,  ///< N saltos de mesma duração que começam altos e diminuem (C = decaimento)
};

/// O último tipo de curva conhecido: os limites de leitura/validação usam este
/// nome, não `Steps`, para um tipo novo não ser recusado como lixo.
inline constexpr Interpolation kLastInterpolation = Interpolation::BounceDecay;
static_assert(static_cast<u8>(Interpolation::FreeCurve) == 16 && static_cast<u8>(Interpolation::BounceDecay) == 18,
              "Interpolation é contrato de arquivo: só acrescente no fim");

/// Modo da máscara na pilha (AE). `None` entra no FIM para os projetos
/// gravados antes dele continuarem com os mesmos números.
enum class MaskOperation : u8 {
    Add = 0, Subtract, Intersect, Difference, None,
    // AE compositing (2026-11-10): Clarear = união pelo maior valor (max),
    // Escurecer = interseção pelo menor (min).
    Lighten, Darken,
};
inline constexpr MaskOperation kLastMaskOperation = MaskOperation::Darken;
static_assert(static_cast<u8>(MaskOperation::None) == 4 && static_cast<u8>(MaskOperation::Darken) == 6,
              "MaskOperation é contrato de arquivo: só acrescente no fim");

/// Track matte: a camada só aparece através do alfa/luma de outra (a matte,
/// que deixa de ser desenhada por conta própria — semântica do AE).
enum class MatteMode : u8 {
    None = 0, Alpha, AlphaInverted, Luma, LumaInverted,
};

enum class TrackProperty : u16 {
    // Transform
    PositionX = 0, PositionY, PositionZ,
    ScaleX, ScaleY, ScaleZ,
    RotationX, RotationY, RotationZ,
    AnchorX, AnchorY, AnchorZ,
    Opacity,
    SkewX, SkewY,
    // Câmera
    Fov, FocalLength, FocusDistance, Aperture, NearPlane, FarPlane,
    // Luz
    LightIntensity, LightColorR, LightColorG, LightColorB,
    LightConeAngle, LightPenumbra,
    // Material / 3D
    MaterialMetallic, MaterialRoughness,
    // Texto
    TextTracking,
    // Time remap
    TimeRemap,
    // Efeito (o índice do parâmetro vem junto no TrackRef)
    EffectParam,
    // Áudio (no fim: os números anteriores estão gravados em projetos)
    AudioVolume,       ///< volume linear (1 = 100%), animável
    TextAnimParam,     ///< parâmetro de animador de texto (effectIndex = animador, paramIndex = TextAnimParam)
    VectorParam,       ///< parâmetro de grupo vetorial (effectIndex = grupo, paramIndex = VectorParam)
    ShapeParam,        ///< parâmetro da forma (paramIndex = o mesmo de ShapeSetParam: 1 raio, 2 lados, 3 raio interno, 4 contorno, 5 largura, 6 altura, 7..14 shape::Param)
    ParticleParam,     ///< parâmetro do Aurea Particular (paramIndex = ParticleParam)
    MaterialParam,     ///< imported material: effectIndex=materialIndex, paramIndex=RGBA/metallic/roughness
    CameraBlur,        ///< lente: força do desfoque de profundidade (× o círculo de confusão físico)
    Speed,             ///< velocidade do conteúdo animada (quadros da fonte por quadro); a fonte = integral dela
    LayerAnimParam,    ///< parâmetro de animador de camada (effectIndex = animador, paramIndex = LayerAnimParam)
    RigBone,           ///< rotação do osso do rig 2D, graus (paramIndex = id da junta na ponta do osso)
    ShapePart,         ///< parte da forma 3D (effectIndex = parte, paramIndex = canal 0..8: pos XYZ, rot XYZ °, escala XYZ)
    MaskParam,         ///< máscara: effectIndex = id estável, paramIndex = 0 feather, 1 expansão, 2 opacidade
    MeshWarp,          ///< malha de deformação inteira: effectIndex = id estável, paramIndex = 0; dados em EffectInstance::meshes
    BonePose,          ///< osso do rig 3D (RigPose.hpp): effectIndex = nó da junta, paramIndex = 0..2 rotação XYZ ° por cima da animação
    TextPathFirstMargin, ///< texto no caminho: margem inicial (px ao longo do caminho; o valor parado é TextData::pathOffset)
    TextPathLastMargin,  ///< texto no caminho: margem final (px antes do fim do caminho)
    /// Keys de FORMA (morph) de um caminho vetorial: effectIndex = grupo,
    /// paramIndex = caminho; dados em VectorPath::keys (trilha virtual, como a
    /// MeshWarp: a timeline e o editor de curva os veem como keyframes).
    VectorPath,
    /// Keys do CAMINHO de uma máscara: effectIndex = id da máscara, paramIndex = 0;
    /// dados em Mask::pathKeys (trilha virtual, como a VectorPath).
    MaskPath,
    /// AE animation (v68): keys do TEXTO-FONTE (o "Source Text" do AE): trilha
    /// virtual de keys congelados (hold); dados em TextData::sourceKeys.
    /// effectIndex = 0, paramIndex = 0.
    TextSource,
    /// Câmera de dois nós: o Ponto de Interesse (px do espaço do pai), animável.
    CameraPoiX, CameraPoiY, CameraPoiZ,
    /// EVOLUÇÃO do clipe de animação do modelo 3D importado (v75): 0..1 do
    /// clipe escolhido (Model3DData::animProgress é o valor parado; negativo =
    /// o clipe toca sozinho com o tempo da camada). effectIndex = kInvalidIndex,
    /// paramIndex = 0. Ver model_clip_seconds (Layer.hpp).
    ModelAnimProgress,
    /// VELOCIDADE do clipe do modelo 3D com keyframe (v76; painel 3D ›
    /// Animação): 1 = 100 %. O valor parado é Model3DData::timeScale; com
    /// keyframes, o tempo do clipe é a integral dela (Layer::speed_integral),
    /// como a Velocidade do conteúdo. effectIndex = kInvalidIndex, paramIndex = 0.
    ModelAnimSpeed,
    /// Estilo CARTOON do texto 3D (Text3DSpec::style): o CONTORNO com keyframe.
    /// paramIndex 0 = largura (px da composição), 1..3 = cor R/G/B (sRGB 0..1).
    /// O valor parado é o da receita (Text3DSpec::outlineWidth/outlineColor).
    /// effectIndex = kInvalidIndex.
    Text3DOutline,
    /// LUZ DO OBJETO com keyframe (o ambiente próprio de um objeto 3D:
    /// Layer::environment*). paramIndex 0 = luz e reflexo (intensidade linear,
    /// 1 = 100 %), 1 = giro da luz (graus, em torno do eixo vertical), 2 =
    /// exposição (linear), 3 = altura da luz (graus, inclina o ambiente em
    /// torno do eixo X da câmera). O giro e a altura giram o MAPA inteiro: a
    /// luz principal do estúdio/HDRI e os reflexos andam juntos. O valor parado
    /// é o da camada; vale só com a luz própria ligada. effectIndex = kInvalidIndex.
    ObjectLight,
    _Count,
};
static_assert(static_cast<u16>(TrackProperty::MeshWarp) == 44);
static_assert(static_cast<u16>(TrackProperty::BonePose) == 45);
static_assert(static_cast<u16>(TrackProperty::TextPathLastMargin) == 47);
static_assert(static_cast<u16>(TrackProperty::VectorPath) == 48);
static_assert(static_cast<u16>(TrackProperty::MaskPath) == 49);
static_assert(static_cast<u16>(TrackProperty::TextSource) == 50 && static_cast<u16>(TrackProperty::CameraPoiZ) == 53);
static_assert(static_cast<u16>(TrackProperty::ModelAnimProgress) == 54);
static_assert(static_cast<u16>(TrackProperty::ModelAnimSpeed) == 55);
static_assert(static_cast<u16>(TrackProperty::Text3DOutline) == 56);
static_assert(static_cast<u16>(TrackProperty::ObjectLight) == 57);

enum class ExportCodec : u16 {
    H264 = 0, HEVC, AV1, ProRes,
};

enum class AudioCodec : u16 {
    AAC = 0, PCM,
};

enum class ColorSpace : u16 {
    Unknown = 0,
    SRGB, Rec709, DisplayP3, Rec2020, HDR10, HLG,
};

/// Layout de memória de um frame de vídeo decodificado. Os valores novos
/// entram SEMPRE no fim: o número pode ter sido gravado em cache de proxy.
enum class PixelFormat : u16 {
    Unknown = 0,
    RGBA8, RGBA16F,
    NV12,     ///< Y + CbCr intercalado, 8 bits (o caso comum de H.264)
    P010,     ///< Y + CbCr intercalado, 10 bits em 16 (HEVC Main10, HDR)
    NV21,     ///< Y + CrCb intercalado (câmeras antigas)
    YUV420P,  ///< três planos separados, 8 bits (I420)
    /// Formato opaco do fabricante: só a GPU sabe ler, via conversão YCbCr.
    /// É o que o MediaCodec entrega no caminho zero-copy.
    Opaque,
};

/// Formato de textura da GPU. Os valores novos entram no fim, pelo mesmo
/// motivo do PixelFormat.
enum class SceneDepthResolution : u8 { None, Half, Full };

enum class SurfaceFormat : u16 {
    R8 = 0, RG8, RGBA8, R16F, RGBA16F, R32F, Depth24, Depth32F,
    R16,      ///< unorm 16 — plano Y de P010 enviado pela CPU
    RG16,     ///< unorm 16 — plano CbCr de P010
    BGRA8,
    RG16F,
    RGBA32F,
    // Texturas de material (3D). A GPU lineariza o sRGB ao amostrar — o filtro
    // bilinear e os mipmaps ficam corretos (filtrar em sRGB escurece bordas).
    RGBA8_sRGB,
    // Comprimidos por bloco 4×4 (KTX2/Basis transcodificado). 1 byte/texel.
    BC7, BC7_sRGB,
    ETC2_RGBA8, ETC2_RGBA8_sRGB,
    ASTC4x4, ASTC4x4_sRGB,
};

enum class ScalingMode : u16 {
    Fit = 0, Fill, Stretch,
};

/// Escala de renderização do preview. Mora aqui, e não em DeviceCapabilities,
/// porque é uma preferência que o PROJETO guarda (o usuário reabre e encontra a
/// tela como deixou) — e o arquivo .aurea não deve carregar o cabeçalho de
/// plataforma só para gravar um byte.
enum class PreviewScale : u8 {
    Auto = 0,   ///< o controlador adaptativo decide
    Full,
    Half,
    Quarter,
    Eighth,
};

} // namespace aurea
