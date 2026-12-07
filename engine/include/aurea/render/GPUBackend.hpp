// =============================================================================
//  Aurea / render / GPUBackend.hpp
//
//  A fronteira entre o motor e a API gráfica.
//
//  REGRA: nada acima desta interface menciona Vulkan ou Metal. O FrameGraph, o
//  compositor, os efeitos e o export falam em `TextureHandle`, `PipelineHandle`
//  e `CommandList`. O backend Vulkan (Android, e o host de testes) e o Metal
//  (iOS, próxima fase) implementam isto — e o mesmo código de composição roda
//  nos dois. Preview e export idênticos são consequência da arquitetura.
//
//  AS TRÊS DECISÕES QUE MOLDAM A INTERFACE:
//
//   1. SHADER É SPIR-V COMPILADO NO BUILD. Não existe compilação de GLSL em
//      runtime no caminho do quadro: o custo (dezenas de ms) cairia no meio do
//      playback. O Metal recebe MSL gerado do mesmo SPIR-V, também no build.
//      A exceção são os PLUGINS de efeito: o GLSL deles vira SPIR-V no aparelho
//      ao instalar/abrir (RuntimeShaders.hpp), nunca durante o playback, e
//      entra por `create_runtime_shader`.
//
//   2. LAYOUT DE RECURSOS UNIVERSAL. Todo pipeline do Aurea enxerga o mesmo
//      conjunto de slots (ver `binding::`). Um efeito novo não cria layout de
//      descritor novo, e o descritor de um passe é montado por slot, sem o
//      motor saber o que é `VkDescriptorSetLayout`.
//
//   3. QUEM DECIDE A BARREIRA É O FRAMEGRAPH; QUEM CONHECE O ESTADO É O
//      BACKEND. O grafo diz "esta textura agora vai ser lida em shader"; o
//      backend sabe em que layout ela está e emite a transição mínima. Assim
//      o grafo não precisa saber de `VkImageLayout`, e o backend não precisa
//      entender dependências entre passes.
// =============================================================================
#pragma once

#include "aurea/media/VideoTypes.hpp"
#include "aurea/core/Types.hpp"
#include "aurea/core/Result.hpp"
#include "aurea/core/Math.hpp"
#include "aurea/render/GPUCapabilities.hpp"
#include <array>
#include <limits>
#include <optional>
#include <string>

namespace aurea {

// -----------------------------------------------------------------------------
// Handles opacos. Nada aqui é ponteiro: um handle pode ser validado e
// sobrevive à recriação do swapchain.
// -----------------------------------------------------------------------------
template <typename Tag>
struct GpuHandle {
    u64 id = 0;
    [[nodiscard]] bool valid() const noexcept { return id != 0; }
    friend constexpr bool operator==(GpuHandle, GpuHandle) noexcept = default;
};

struct TextureTag;
struct BufferTag;
struct PipelineTag;
struct SamplerTag;
struct ShaderTag;

using TextureHandle  = GpuHandle<TextureTag>;
using BufferHandle   = GpuHandle<BufferTag>;
using PipelineHandle = GpuHandle<PipelineTag>;
using SamplerHandle  = GpuHandle<SamplerTag>;
using ShaderHandle   = GpuHandle<ShaderTag>;

// -----------------------------------------------------------------------------
// Layout universal de recursos.
//
// Todo shader do Aurea declara (no máximo) estes slots, no set 0:
//
//   binding 0..11 sampler       u_tex0..u_tex11  (entrada, máscara, LUT; no 3D:
//                                                 5 texturas de material + IBL
//                                                 + sombra)
//   binding 12    uniform block u_params          (parâmetros do passe)
//   binding 13..14 image2D      u_img0..u_img1   (saída de compute)
//   binding 15    buffer        u_data            (reduções, matrizes de junta)
//
//   push constants: até 128 bytes (o mínimo garantido pelo Vulkan).
//
// O `common/bindings.glsl` declara exatamente isto — é a mesma tabela dos dois
// lados, e mudar um sem o outro quebra na validação, não em produção.
// -----------------------------------------------------------------------------
namespace binding {
    inline constexpr u32 kTextureSlots      = 12;
    inline constexpr u32 kUniform           = 12;
    inline constexpr u32 kStorageImage0     = 13;
    inline constexpr u32 kStorageImageSlots = 2;
    inline constexpr u32 kStorageBuffer     = 15;
    /// Segundo storage buffer do passe (16): dado AUXILIAR que não pode
    /// disputar o 15 com o dado principal do shader — o histórico de emissão
    /// das partículas (8.2) mora aqui.
    inline constexpr u32 kStorageBuffer1    = 16;
    inline constexpr u32 kStorageBufferSlots = 2;
    inline constexpr u32 kBindingCount      = 17;
    inline constexpr u32 kPushConstantBytes = 128;
    /// Tamanho máximo de um bloco de uniform por passe. 1 KB cobre a matriz de
    /// cor de 16 operações fundidas com folga; passar disso é sinal de que o
    /// dado deveria ser textura ou storage buffer.
    inline constexpr u32 kMaxUniformBytes   = 4096;   // 0.4.6: plugins com 64 parametros (Metal setBytes vai ate 4 KB)
}

// -----------------------------------------------------------------------------
// Estado de uso de um recurso. O FrameGraph pede; o backend traduz em layout
// e barreira.
// -----------------------------------------------------------------------------
enum class ResourceState : u8 {
    Undefined = 0,
    ShaderRead,        ///< amostrada em fragment ou compute
    ColorAttachment,   ///< alvo de render pass
    StorageWrite,      ///< escrita de compute (image2D)
    StorageReadWrite,
    TransferSrc,
    TransferDst,
    Present,           ///< pronta para o swapchain
    DepthAttachment,   ///< profundidade de render pass (teste e escrita)
};

enum class LoadOp : u8 {
    Clear = 0,
    Load,
    DontCare,   ///< o passe cobre o alvo inteiro: não pagar leitura de memória
};

// -----------------------------------------------------------------------------
// Textura
// -----------------------------------------------------------------------------
struct TextureDesc {
    u32 width  = 0;
    u32 height = 0;
    u32 depth  = 1;
    u32 layers = 1;
    u32 mipLevels = 1;
    /// Cubemap (ambiente/IBL): `layers` = 6, uma face por camada.
    bool cube = false;
    SurfaceFormat format = SurfaceFormat::RGBA8;
    u32 sampleCount = 1;

    /// Uso declarado. O backend escolhe memória e flags a partir disto.
    bool sampled      = true;
    bool renderTarget = false;
    bool storage      = false;
    bool transferSrc  = false;
    bool transferDst  = false;
    /// Anexo TRANSITÓRIO: só vive dentro de um render pass (alvo MSAA que é
    /// resolvido no fim, profundidade só de teste). Em GPU tile-based ele fica
    /// no tile e nunca vai para a memória: Vulkan `TRANSIENT_ATTACHMENT` com
    /// memória `LAZILY_ALLOCATED` quando existe; Metal `Memoryless`. Não pode
    /// ser amostrado nem copiado (`sampled`/`transfer*` são ignorados).
    bool transient    = false;

    /// Nome para validação/depuração. Não entra na identidade da textura.
    const char* debugName = nullptr;

    [[nodiscard]] bool is_depth() const noexcept {
        return format == SurfaceFormat::Depth24 || format == SurfaceFormat::Depth32F;
    }
    [[nodiscard]] u32 bytes_per_pixel() const noexcept { return surface_format_bytes(format); }
    [[nodiscard]] u64 estimated_bytes() const noexcept {
        if (!width || !height) return 0;
        const bool compressed = format == SurfaceFormat::BC7 || format == SurfaceFormat::BC7_sRGB
            || format == SurfaceFormat::ETC2_RGBA8 || format == SurfaceFormat::ETC2_RGBA8_sRGB
            || format == SurfaceFormat::ASTC4x4 || format == SurfaceFormat::ASTC4x4_sRGB;
        constexpr u64 max = std::numeric_limits<u64>::max();
        const auto multiply = [](u64 a, u64 b) { return b && a > max / b ? max : a * b; };
        u64 total = 0;
        u32 w = width, h = height, z = depth ? depth : 1;
        const u32 count = mipLevels ? mipLevels : 1;
        for (u32 level = 0; level < count; ++level) {
            // Compressed formats store complete 4x4 blocks even at tiny mip
            // levels. Thin/non-square images cannot use a flat 4/3 multiplier.
            const u64 row = compressed ? (static_cast<u64>(w) + 3) / 4 : w;
            const u64 rows = compressed ? (static_cast<u64>(h) + 3) / 4 : h;
            const u64 bytes = multiply(multiply(multiply(row, rows), z), compressed ? 16 : bytes_per_pixel());
            if (bytes > max - total) return max;
            total += bytes;
            if (w == 1 && h == 1 && z == 1) break;
            w = w > 1 ? w / 2 : 1; h = h > 1 ? h / 2 : 1; z = z > 1 ? z / 2 : 1;
        }
        return multiply(multiply(total, cube ? 6 : (layers ? layers : 1)), sampleCount ? sampleCount : 1);
    }

    /// Duas descrições são intercambiáveis para o pool de texturas quando
    /// forma, formato e uso batem. O nome não conta.
    [[nodiscard]] bool compatible(const TextureDesc& o) const noexcept {
        return width == o.width && height == o.height && depth == o.depth
            && layers == o.layers && mipLevels == o.mipLevels && format == o.format
            && sampleCount == o.sampleCount && sampled == o.sampled
            && renderTarget == o.renderTarget && storage == o.storage
            && transferSrc == o.transferSrc && transferDst == o.transferDst
            && transient == o.transient;
    }

    [[nodiscard]] static constexpr u32 surface_format_bytes(SurfaceFormat f) noexcept {
        switch (f) {
            case SurfaceFormat::R8:       return 1;
            case SurfaceFormat::RG8:      return 2;
            case SurfaceFormat::RGBA8:    return 4;
            case SurfaceFormat::BGRA8:    return 4;
            case SurfaceFormat::R16F:     return 2;
            case SurfaceFormat::R16:      return 2;
            case SurfaceFormat::RG16:     return 4;
            case SurfaceFormat::RG16F:    return 4;
            case SurfaceFormat::RGBA16F:  return 8;
            case SurfaceFormat::R32F:     return 4;
            case SurfaceFormat::RGBA32F:  return 16;
            case SurfaceFormat::Depth24:  return 4;
            case SurfaceFormat::Depth32F: return 4;
            case SurfaceFormat::RGBA8_sRGB: return 4;
            case SurfaceFormat::BC7: case SurfaceFormat::BC7_sRGB:
            case SurfaceFormat::ETC2_RGBA8: case SurfaceFormat::ETC2_RGBA8_sRGB:
            case SurfaceFormat::ASTC4x4: case SurfaceFormat::ASTC4x4_sRGB:
                return 1;   // 16 bytes por bloco 4×4
        }
        return 4;
    }
};

// -----------------------------------------------------------------------------
// Buffer
// -----------------------------------------------------------------------------
enum class BufferUsage : u32 {
    None     = 0,
    Uniform  = 1u << 0,
    Storage  = 1u << 1,
    Vertex   = 1u << 2,
    Index    = 1u << 3,
    Indirect = 1u << 4,
    TransferSrc = 1u << 5,
    TransferDst = 1u << 6,
};
[[nodiscard]] constexpr BufferUsage operator|(BufferUsage a, BufferUsage b) noexcept {
    return static_cast<BufferUsage>(static_cast<u32>(a) | static_cast<u32>(b));
}
[[nodiscard]] constexpr bool has_flag(BufferUsage set, BufferUsage flag) noexcept {
    return (static_cast<u32>(set) & static_cast<u32>(flag)) != 0;
}

/// Quem acessa a memória do buffer.
enum class MemoryAccess : u8 {
    GpuOnly = 0,   ///< só a GPU; subir dado exige staging
    Upload,        ///< a CPU escreve, a GPU lê (mapeado persistente)
    Readback,      ///< a GPU escreve, a CPU lê (export, testes)
};

struct BufferDesc {
    usize bytes = 0;
    BufferUsage usage = BufferUsage::Storage;
    MemoryAccess access = MemoryAccess::GpuOnly;
    const char* debugName = nullptr;
};

// -----------------------------------------------------------------------------
// Sampler
// -----------------------------------------------------------------------------
struct SamplerDesc {
    enum class Filter : u8 { Nearest = 0, Linear };
    enum class Mipmap : u8 { Nearest = 0, Linear };
    enum class Wrap : u8 { Repeat = 0, ClampToEdge, MirroredRepeat, ClampToBorder };

    Filter minFilter = Filter::Linear;
    Filter magFilter = Filter::Linear;
    Mipmap mipmap    = Mipmap::Nearest;
    Wrap   wrapU = Wrap::ClampToEdge;
    Wrap   wrapV = Wrap::ClampToEdge;
    /// Borda transparente (0,0,0,0) quando `ClampToBorder`. É o que efeito de
    /// vizinhança usa para não "esticar" a última coluna da imagem.
    f32    maxAnisotropy = 1.0f;
    /// Sampler de COMPARAÇÃO (mapa de sombra, `sampler2DShadow`): o hardware
    /// compara a referência com a profundidade e devolve 1 quando
    /// referência ≤ profundidade (LessOrEqual). Com filtro linear a GPU faz o
    /// PCF 2×2 bilinear de graça. Só para texturas de profundidade.
    bool   compare = false;

    friend constexpr bool operator==(const SamplerDesc&, const SamplerDesc&) noexcept = default;
};

// -----------------------------------------------------------------------------
// Shader e pipeline
// -----------------------------------------------------------------------------
enum class ShaderStage : u8 { Vertex = 0, Fragment, Compute };

struct ShaderDesc {
    ShaderStage stage = ShaderStage::Fragment;
    /// SPIR-V gerado no build (glslc) — ou, em `create_runtime_shader`, pelo
    /// glslang no aparelho (plugins). Nunca GLSL cru.
    const u32* spirv = nullptr;
    usize      spirvBytes = 0;
    const char* entryPoint = "main";
    const char* debugName = nullptr;
};

enum class Topology : u8 { TriangleList = 0, TriangleStrip, PointList, LineList };

[[nodiscard]] constexpr bool is_block_compressed(SurfaceFormat f) noexcept {
    return f == SurfaceFormat::BC7 || f == SurfaceFormat::BC7_sRGB || f == SurfaceFormat::ETC2_RGBA8
        || f == SurfaceFormat::ETC2_RGBA8_sRGB || f == SurfaceFormat::ASTC4x4 || f == SurfaceFormat::ASTC4x4_sRGB;
}

/// Formato de um atributo de vértice. Só o necessário para 3D: posições e
/// normais em float, UV em float ou unorm16, cor e pesos em unorm8, índices
/// de junta em u8/u16.
enum class VertexFormat : u8 {
    Float = 0, Float2, Float3, Float4,
    UByte4Norm,    ///< cor, pesos de skin
    UShort2Norm,   ///< UV compacto
    UShort4Norm,   ///< pesos de skin (16 bits)
    UByte4,        ///< índices de junta (até 256)
    UShort4,       ///< índices de junta (até 65536)
    Short4Norm,    ///< normal/tangente compactas
};

struct VertexAttribute {
    u32 location = 0;
    u32 binding = 0;
    VertexFormat format = VertexFormat::Float3;
    u32 offset = 0;
};

struct VertexBindingDesc {
    u32 stride = 0;
    bool perInstance = false;
};

/// Layout de vértices do pipeline. Vazio = o shader gera os vértices sozinho
/// (quads 2D do compositor). Cada fluxo (posição, normal, UV…) pode ficar num
/// buffer próprio: a sombra lê só posições e não paga banda das outras.
struct VertexLayout {
    static constexpr u32 kMaxAttributes = 10;
    static constexpr u32 kMaxBindings = 8;
    VertexAttribute   attributes[kMaxAttributes]{};
    u32               attributeCount = 0;
    VertexBindingDesc bindings[kMaxBindings]{};
    u32               bindingCount = 0;

    void add(u32 location, u32 binding, VertexFormat format, u32 offset = 0) noexcept {
        if (attributeCount < kMaxAttributes) attributes[attributeCount++] = VertexAttribute{location, binding, format, offset};
    }
    void set_binding(u32 binding, u32 stride, bool perInstance = false) noexcept {
        if (binding >= kMaxBindings) return;
        bindings[binding] = VertexBindingDesc{stride, perInstance};
        if (binding + 1 > bindingCount) bindingCount = binding + 1;
    }
};

enum class CompareOp : u8 { Never = 0, Less, Equal, LessOrEqual, Greater, NotEqual, GreaterOrEqual, Always };
enum class CullMode : u8 { None = 0, Back, Front };
enum class IndexType : u8 { U16 = 0, U32 };

struct DepthState {
    bool test = false;
    bool write = false;
    CompareOp compare = CompareOp::LessOrEqual;
    /// Viés de profundidade (mapas de sombra). 0 = desligado.
    f32 biasConstant = 0.0f;
    f32 biasSlope = 0.0f;
};

struct PipelineDesc {
    bool isCompute = false;

    ShaderHandle vertexShader{};     ///< ignorado quando isCompute
    ShaderHandle fragmentShader{};   ///< ignorado quando isCompute
    ShaderHandle computeShader{};    ///< usado só quando isCompute

    /// Blend de hardware. Todo alvo do Aurea é PRÉ-MULTIPLICADO: `Normal` é
    /// `src + dst*(1-srcA)`. Modos que não cabem em blend fixo não passam por
    /// aqui — o compositor os faz em shader com leitura do destino.
    bool      blendEnabled = false;
    BlendMode blend = BlendMode::Normal;

    SurfaceFormat colorFormat = SurfaceFormat::RGBA16F;
    /// Segundo anexo de cor (MRT) — o passe 3D escreve a cena HDR (linear,
    /// sem teto) num alvo e o conteúdo 2D (planos, partículas), já no espaço
    /// de exibição, no outro. Mesmo blend nos dois. `hasColor1` falso = um só.
    bool          hasColor1 = false;
    SurfaceFormat colorFormat1 = SurfaceFormat::RGBA16F;
    Topology topology = Topology::TriangleList;
    /// Amostras por pixel (MSAA): 1, 2, 4 ou 8. O render pass que usa o
    /// pipeline tem de ter a mesma contagem em todos os anexos.
    u32 sampleCount = 1;
    /// Alpha-to-coverage (+ alpha-to-one quando o aparelho tem): o alfa da
    /// saída 0 vira máscara de cobertura das amostras. É o recorte (glTF MASK)
    /// sem serrilhado quando há MSAA. Ignorado com `sampleCount` 1.
    bool alphaToCoverage = false;

    // --- 3D ------------------------------------------------------------------
    VertexLayout vertexLayout{};
    DepthState   depth{};
    /// Formato do anexo de profundidade do render pass. Só vale com
    /// `hasDepth`; um pipeline com profundidade é compatível apenas com passes
    /// que também a tenham.
    bool         hasDepth = false;
    SurfaceFormat depthFormat = SurfaceFormat::Depth32F;
    /// Sem cor (passe de sombra): só profundidade.
    bool         depthOnly = false;
    CullMode     cull = CullMode::None;
    bool         frontFaceCCW = true;

    /// Sampler imutável no slot 0. É como a conversão YCbCr entra: o Vulkan
    /// exige que o sampler de uma imagem externa (NV12/P010 do decoder) seja
    /// gravado no layout do pipeline. O handle vem de `import_external_image`.
    SamplerHandle immutableSampler0{};

    const char* debugName = nullptr;
};

// -----------------------------------------------------------------------------
// Imagem externa — o frame do decoder, sem cópia.
// -----------------------------------------------------------------------------
struct ExternalImageDesc {
    /// AHardwareBuffer* no Android, CVPixelBufferRef no iOS.
    void* nativeHandle = nullptr;
    u32 width = 0;
    u32 height = 0;
    PixelFormat format = PixelFormat::Opaque;
    /// Matriz e faixa DO ARQUIVO. A conversão YCbCr do sampler usa estes
    /// valores, nunca a sugestão do gralloc (que muitos aparelhos, e o
    /// emulador, preenchem errado).
    YCbCrMatrix matrix = YCbCrMatrix::BT709;
    bool fullRange = false;
};

/// Resultado de uma importação. `sampler` é o sampler de conversão YCbCr que
/// o pipeline de leitura precisa receber em `immutableSampler0`; `formatKey`
/// identifica o formato externo, para o chamador cachear o pipeline certo.
struct ExternalTexture {
    TextureHandle texture{};
    SamplerHandle sampler{};
    u64 formatKey = 0;
    /// A amostra já sai em RGB não linear (o sampler converteu com a matriz do
    /// arquivo, ou o buffer já era RGB): o shader só decodifica curva e
    /// primárias.
    bool rgb = false;
};

// -----------------------------------------------------------------------------
// Superfície de apresentação
// -----------------------------------------------------------------------------
struct SurfaceDesc {
    void* nativeWindow = nullptr;   ///< ANativeWindow* / CAMetalLayer*
    u32   width  = 0;
    u32   height = 0;
    /// VSync. O preview SEMPRE usa: desenhar frames que o display não mostra
    /// só gasta bateria e esquenta o aparelho.
    bool  vsync = true;
};

/// Rotação que a superfície pede. No Android o compositor do sistema giraria
/// a imagem (custo extra por frame) se o app não fizesse a pré-rotação; o
/// backend informa, e o passe final gira no shader.
enum class SurfaceRotation : u8 { None = 0, Rotate90, Rotate180, Rotate270 };

struct BackendConfig {
    /// Camadas de validação. Ligadas em debug, desligadas em release.
    bool enableValidation = false;
    /// Onde persistir o cache de pipeline entre execuções.
    const char* cacheDirectory = nullptr;
    /// Versão do cache de pipeline (impressão digital dos SPIR-V embutidos).
    /// Mudou (app atualizado, shader novo) → o arquivo antigo é descartado em
    /// vez de crescer para sempre com entradas mortas. 0 = não confere.
    u64 pipelineCacheTag = 0;
    /// Frames em voo (CPU gravando o N+1 enquanto a GPU executa o N).
    u32 framesInFlight = 3;
    /// Liga as timestamp queries por passe (painel DEV).
    bool enableGpuTimers = true;
    /// Restringe ao núcleo Vulkan 1.0 (diagnóstico/compatibilidade).
    bool conservativeVulkan = false;
};

/// Um tempo de GPU medido de um frame já concluído.
struct GpuTiming {
    const char* label = nullptr;   ///< string estática do passe
    u32 id = 0;
    f32 ms = 0.0f;
};

/// Estatística de memória do backend, para o painel.
struct GpuMemoryStats {
    u64 reservedBytes = 0;     ///< blocos pedidos ao driver
    u64 usedBytes = 0;         ///< ocupado por recursos vivos
    u32 blockCount = 0;
    u32 allocationCount = 0;
    u32 textureCount = 0;
    u32 bufferCount = 0;
    u64 uploadBytesThisFrame = 0;
};

struct GpuHeapBudget {
    u64 budgetBytes = 0;  ///< Zero when unavailable.
    u64 usageBytes = 0;   ///< Driver accounting, including this process's backing allocations.
    bool deviceLocal = false;

    [[nodiscard]] constexpr u64 headroom_bytes() const noexcept {
        return budgetBytes > usageBytes ? budgetBytes - usageBytes : 0;
    }
};

struct GpuMemoryBudget {
    std::array<GpuHeapBudget, 16> heaps{};
    u32 heapCount = 0;

    /// An individual allocation must fit in one heap. Ignore host-only heaps.
    [[nodiscard]] constexpr std::optional<u64> largest_device_local_headroom() const noexcept {
        std::optional<u64> largest;
        for (u32 i = 0; i < heapCount && i < heaps.size(); ++i) {
            const auto& heap = heaps[i];
            if (!heap.deviceLocal || !heap.budgetBytes) continue;
            const u64 headroom = heap.headroom_bytes();
            if (!largest || headroom > *largest) largest = headroom;
        }
        return largest;
    }
};

// -----------------------------------------------------------------------------
// Lista de comandos do frame. O backend grava; o motor só descreve.
// -----------------------------------------------------------------------------
struct RenderPassBegin {
    TextureHandle color{};     ///< inválido = passe só de profundidade
    LoadOp  load = LoadOp::Clear;
    f32     clear[4] = {0.0f, 0.0f, 0.0f, 0.0f};

    /// Anexo de profundidade (3D). Inválido = passe 2D, sem profundidade.
    TextureHandle depth{};
    LoadOp  depthLoad = LoadOp::Clear;
    f32     clearDepth = 1.0f;
    /// Guardar a profundidade depois do passe (mapa de sombra, que é lido
    /// depois). Profundidade só de teste não precisa ir para a memória — em
    /// GPU tile-based isso economiza a escrita inteira.
    bool    storeDepth = false;

    /// Segundo alvo de cor (MRT, mesmo tamanho e amostras do primeiro). Usa o
    /// mesmo `load` e `clear` da cor 0.
    TextureHandle color1{};
    /// MSAA: alvos de 1 amostra que recebem a média das amostras no FIM do
    /// passe (resolve no tile, sem ir para a memória em GPU tile-based). Com
    /// resolve, a cor multiamostrada NÃO é guardada (ela deve ser transitória).
    TextureHandle resolve{};
    TextureHandle resolve1{};
    /// Profundidade de 1 amostra (a amostra 0 de cada pixel) para passes que a
    /// leem depois (SSAO, sombras de contato). Só vale quando o aparelho tem
    /// `GPUCapabilities::depthResolveSampleZero`.
    TextureHandle depthResolve{};
};

class CommandList {
public:
    virtual ~CommandList() = default;

    /// Transição de estado. O backend sabe o estado atual e emite o mínimo;
    /// `discard` diz que o conteúdo anterior não importa (primeira escrita de
    /// um recurso transitório) — em GPU tile-based isso economiza uma leitura
    /// inteira da textura.
    virtual void barrier(TextureHandle texture, ResourceState newState,
                         bool discard = false) noexcept = 0;

    virtual void begin_render_pass(const RenderPassBegin& pass) noexcept = 0;
    virtual void end_render_pass() noexcept = 0;

    virtual void bind_pipeline(PipelineHandle pipeline) noexcept = 0;
    virtual void bind_texture(u32 slot, TextureHandle texture, SamplerHandle sampler) noexcept = 0;
    virtual void bind_storage_image(u32 slot, TextureHandle texture) noexcept = 0;
    virtual void bind_storage_buffer(BufferHandle buffer) noexcept = 0;
    /// Storage buffer no slot `slot` (0 = binding 15, o mesmo de
    /// `bind_storage_buffer`; 1 = binding 16). Sem chamada, o slot lê um
    /// buffer vazio do backend.
    virtual void bind_storage_buffer_at(u32 slot, BufferHandle buffer) noexcept = 0;

    /// Bloco de parâmetros do passe. Copiado para o anel de uniforms do frame
    /// — o chamador pode reusar a memória logo em seguida.
    virtual void set_uniforms(const void* data, u32 bytes) noexcept = 0;
    virtual void push_constants(const void* data, u32 bytes) noexcept = 0;

    /// Viewport em pixels do alvo. Sem chamada, vale o alvo inteiro.
    virtual void set_viewport(f32 x, f32 y, f32 w, f32 h) noexcept = 0;
    virtual void set_scissor(i32 x, i32 y, u32 w, u32 h) noexcept = 0;

    virtual void draw(u32 vertexCount, u32 instanceCount = 1, u32 firstVertex = 0) noexcept = 0;

    // --- Geometria 3D ----------------------------------------------------------
    virtual void bind_vertex_buffer(u32 binding, BufferHandle buffer, u64 offset = 0) noexcept = 0;
    virtual void bind_index_buffer(BufferHandle buffer, u64 offset, IndexType type) noexcept = 0;
    virtual void draw_indexed(u32 indexCount, u32 instanceCount = 1, u32 firstIndex = 0,
                              i32 vertexOffset = 0, u32 firstInstance = 0) noexcept = 0;
    virtual void dispatch(u32 groupsX, u32 groupsY, u32 groupsZ) noexcept = 0;

    virtual void copy_texture(TextureHandle src, TextureHandle dst) noexcept = 0;
    virtual void copy_texture_to_buffer(TextureHandle src, BufferHandle dst) noexcept = 0;

    /// Marca de tempo por passe. `label` precisa ser string estática: o
    /// resultado só volta alguns frames depois, quando a GPU terminou.
    virtual void begin_timer(const char* label) noexcept = 0;
    virtual void end_timer() noexcept = 0;

    /// Rótulo para RenderDoc/validação. Sem custo quando não há depurador.
    virtual void begin_label(const char* label) noexcept = 0;
    virtual void end_label() noexcept = 0;

    /// Safe boundary after a complete graph pass (outside render passes,
    /// timers and labels). Backends may finish a native command buffer here;
    /// all buffers still belong to one frame and complete on its single fence.
    [[nodiscard]] virtual Status finish_pass() noexcept { return OkStatus; }

    /// Make storage writes visible to the following compute, draw or copy.
    /// Record outside a render pass, including between consecutive dispatches.
    virtual void storage_barrier() noexcept {}

    /// Copy a positive multiple of four bytes from offset zero. Record outside
    /// a render pass using distinct buffers created with transfer usage.
    [[nodiscard]] virtual Status copy_buffer(BufferHandle, BufferHandle, u64) noexcept {
        return Status{Errc::NotSupported, "buffer copies unavailable"};
    }
};

// -----------------------------------------------------------------------------
// Frame
// -----------------------------------------------------------------------------
struct FrameBegin {
    CommandList* commands = nullptr;
    /// Imagem do swapchain, ou inválido quando não há superfície (export,
    /// testes, app em segundo plano).
    TextureHandle backbuffer{};
    u32 backbufferWidth = 0;
    u32 backbufferHeight = 0;
    SurfaceFormat backbufferFormat = SurfaceFormat::RGBA8;
    SurfaceRotation rotation = SurfaceRotation::None;
    /// Número monotônico do frame.
    u64 frameNumber = 0;
};

// -----------------------------------------------------------------------------
// Backend
// -----------------------------------------------------------------------------
class GPUBackend {
public:
    virtual ~GPUBackend() = default;

    [[nodiscard]] virtual const char* name() const noexcept = 0;
    [[nodiscard]] virtual const GPUCapabilities& capabilities() const noexcept = 0;

    // --- Ciclo de vida --------------------------------------------------------
    [[nodiscard]] virtual Status initialize(const BackendConfig& config) noexcept = 0;
    virtual void shutdown() noexcept = 0;

    // --- Superfície -----------------------------------------------------------
    //
    // O Android destrói a superfície ao ir para segundo plano e entrega OUTRA
    // ao voltar. Só o swapchain é refeito: pipelines, texturas e caches
    // sobrevivem, e é por isso que voltar do background é instantâneo.
    [[nodiscard]] virtual Status attach_surface(const SurfaceDesc& desc) noexcept = 0;
    virtual void detach_surface() noexcept = 0;
    [[nodiscard]] virtual Status resize_surface(u32 width, u32 height) noexcept = 0;
    [[nodiscard]] virtual bool has_surface() const noexcept = 0;

    // --- Frame ----------------------------------------------------------------
    /// Espera o contexto de frame mais antigo ficar livre (fence) e começa a
    /// gravar. Com superfície, adquire a imagem do swapchain. Devolve
    /// `SurfaceLost` quando o swapchain precisa ser refeito e não pôde ser.
    [[nodiscard]] virtual Status begin_frame(FrameBegin& out) noexcept = 0;
    /// Submete e, se houver backbuffer, apresenta.
    [[nodiscard]] virtual Status end_frame() noexcept = 0;
    /// Whether discard_frame can finish a frame without changing the visible
    /// picture. Backends with an acquired swapchain image must opt in only
    /// after implementing that image's ownership/release correctly.
    [[nodiscard]] virtual bool can_discard_frame() const noexcept { return false; }
    /// Finish recorded commands and normal fence/resource retirement, but do
    /// not present the acquired backbuffer. No extra full-resolution copy is
    /// required. The default retains the existing end_frame behavior; callers
    /// must check can_discard_frame before relying on picture continuity.
    [[nodiscard]] virtual Status discard_frame() noexcept { return end_frame(); }
    /// Keep the one already acquired display target through serial submissions.
    /// Intermediates are offscreen; begin_leased_frame opens only the final
    /// presentation with the same texture/extent/rotation, without acquiring.
    [[nodiscard]] virtual bool can_lease_presentable_frame() const noexcept { return false; }
    [[nodiscard]] virtual Status begin_presentable_frame_lease() noexcept {
        return Status{Errc::NotSupported, "presentable frame lease unavailable"};
    }
    [[nodiscard]] virtual Status begin_leased_frame(FrameBegin&) noexcept {
        return Status{Errc::NotSupported, "presentable frame lease unavailable"};
    }
    /// Never waits on the CPU. Backing read by submitted work remains retained
    /// until its real fence, including cancellation before final presentation.
    virtual void end_presentable_frame_lease() noexcept {}

    /// Frame OFFSCREEN: NÃO adquire nem apresenta nada na tela.
    ///
    /// É o frame de quem roda fora da thread de render — prévia de efeito e
    /// export. Abrir um frame com superfície ali significa disputar o
    /// swapchain e, no `end_frame`, APRESENTAR um quadro que não é o da tela;
    /// e a superfície pode estar sendo refeita pelo ciclo de vida no mesmo
    /// instante (rotação, app indo para segundo plano), sem relação alguma com
    /// o lock do renderizador. Num driver de verdade isso derruba o processo.
    ///
    /// O `FrameBegin` sai com `backbuffer` inválido, e o `end_frame` seguinte
    /// só submete — nunca apresenta.
    [[nodiscard]] virtual Status begin_offscreen_frame(FrameBegin& out) noexcept = 0;

    // --- Recursos -------------------------------------------------------------
    [[nodiscard]] virtual Result<TextureHandle>  create_texture(const TextureDesc&) noexcept = 0;
    [[nodiscard]] virtual Result<BufferHandle>   create_buffer(const BufferDesc&) noexcept = 0;
    [[nodiscard]] virtual Result<SamplerHandle>  create_sampler(const SamplerDesc&) noexcept = 0;
    /// GLES compiles source in the driver; defer unused effect shaders until
    /// an actual pipeline/prewarm requests them. Other APIs keep eager modules.
    [[nodiscard]] virtual bool defer_shader_creation() const noexcept { return false; }
    [[nodiscard]] virtual Result<ShaderHandle>   create_shader(const ShaderDesc&) noexcept = 0;
    /// Shader de PLUGIN: `desc.spirv` é SPIR-V gerado no aparelho (glslang,
    /// RuntimeShaders.hpp), não um blob embutido. O backend o leva à própria
    /// API — o Vulkan usa o SPIR-V; o GLES traduz para ESSL 3.10 e o Metal para
    /// MSL com o MESMO tradutor e as MESMAS opções do build
    /// (shaderxlate/ShaderTranslate.hpp) e compilam o texto no driver. `error`
    /// (opcional) recebe a mensagem do tradutor ou do driver. O handle é um
    /// shader comum: `create_pipeline` e `destroy_shader` valem igual.
    [[nodiscard]] virtual Result<ShaderHandle> create_runtime_shader(const ShaderDesc& desc,
                                                                     std::string* error) noexcept {
        (void)desc;
        if (error) *error = "este backend nao compila shaders de plugin";
        return Status{Errc::NotSupported, "backend sem shaders de runtime"};
    }
    [[nodiscard]] virtual Result<PipelineHandle> create_pipeline(const PipelineDesc&) noexcept = 0;
    /// 0.4.6: a mensagem do compilador do DRIVER na última recusa de
    /// create_shader/create_pipeline (GLES: info log). Vazio = o backend não
    /// tem (Vulkan/Metal recebem módulos prontos). A tela de "não iniciou"
    /// mostra o começo dela: sem isso, um aparelho que recusa os shaders
    /// básicos (Mali-T820) só dava para diagnosticar com logcat.
    [[nodiscard]] virtual std::string last_compile_log() const { return {}; }

    /// Destruição ADIADA: o objeto só morre quando a GPU terminou todo frame
    /// que pode tê-lo usado. O handle fica inválido na hora.
    virtual void destroy_texture(TextureHandle) noexcept = 0;
    /// Retire an exclusively owned texture after its last recorded frame use.
    /// Caller guarantees no later frame or immediate submission references it.
    /// Backends without per-frame retirement may conservatively defer normally.
    virtual void retire_texture(TextureHandle texture, u64 lastUsedFrame) noexcept {
        (void)lastUsedFrame;
        destroy_texture(texture);
    }
    virtual void destroy_buffer(BufferHandle) noexcept = 0;
    virtual void destroy_sampler(SamplerHandle) noexcept = 0;
    virtual void destroy_shader(ShaderHandle) noexcept = 0;
    virtual void destroy_pipeline(PipelineHandle) noexcept = 0;

    [[nodiscard]] virtual TextureDesc texture_desc(TextureHandle) const noexcept = 0;

    // --- Dados ----------------------------------------------------------------
    /// Sobe pixels para uma textura (imagem importada, LUT, fallback de vídeo
    /// sem zero-copy). Grava no fluxo de upload do frame atual se houver frame
    /// aberto; caso contrário, submete e espera.
    /// Copies CPU data before returning; callers may release the source memory.
    [[nodiscard]] virtual Status upload_texture(TextureHandle dst, const void* data,
                                                u32 bytesPerRow) noexcept = 0;
    [[nodiscard]] virtual Status write_buffer(BufferHandle dst, usize offset,
                                              const void* data, usize bytes) noexcept = 0;
    [[nodiscard]] virtual Status map_buffer(BufferHandle buffer, void*& outPtr) noexcept = 0;
    virtual void unmap_buffer(BufferHandle buffer) noexcept = 0;

    /// Lê uma textura de volta para a CPU. Síncrono e caro — testes visuais e
    /// export sem caminho de superfície. Nunca no preview.
    /// Sobe um nível de mip (e camada, para cubemap/array) inteiro, com os
    /// dados compactados (linhas sem preenchimento; blocos para comprimidos).
    [[nodiscard]] virtual Status upload_texture_level(TextureHandle dst, u32 mipLevel, u32 layer,
                                                      const void* data, usize bytes) noexcept = 0;
    /// Gera os mips 1..N a partir do 0 (blit linear na GPU). Formatos
    /// comprimidos não geram — trazem os mips prontos do arquivo.
    [[nodiscard]] virtual Status generate_mipmaps(TextureHandle texture) noexcept = 0;

    [[nodiscard]] virtual Status read_texture(TextureHandle src, void* outData,
                                              u32 bytesPerRow) noexcept = 0;

    // --- Zero-copy de mídia ---------------------------------------------------
    [[nodiscard]] virtual Result<ExternalTexture> import_external_image(
        const ExternalImageDesc& img) noexcept = 0;
    /// Libera a textura importada (adiado até a GPU terminar de lê-la).
    virtual void release_external_image(TextureHandle imported) noexcept = 0;
    /// Drop recreatable imports between frames, under the renderer's queue
    /// lock. Submitted reads retain their native buffers until their fence.
    /// Decoder-owned frames remain valid and can be imported again on demand.
    virtual u32 trim_external_images() noexcept { return 0; }
    /// 1.1.5: muda quando o tipo de memória dos anexos transitórios muda (Metal:
    /// memoryless desligado depois de MTLCommandBufferErrorMemoryless). O pool
    /// não reaproveita anexo transitório de outra época.
    [[nodiscard]] virtual u32 transient_attachment_epoch() const noexcept { return 0; }
    /// A single graph can span multiple offline submissions. Its imported
    /// handles, including ones consumed late, must survive automatic stale
    /// import-cache eviction across that scope. Does not change explicit
    /// destruction, GPU fence ownership, or tracked memory accounting.
    virtual void begin_external_image_scope() noexcept {}
    virtual void end_external_image_scope() noexcept {}
    /// Export direto na Surface do encoder (Android, degrau surface-direct):
    /// alvo RGBA8 UNORM com a memória de um AHardwareBuffer novo. `nativeBuffer`
    /// recebe o buffer; a textura é a dona da referência (quem o usar em outra
    /// API faz o próprio acquire). Sem suporte = NotSupported e o export segue
    /// no caminho NV12 de sempre.
    [[nodiscard]] virtual Result<TextureHandle> create_shared_render_target(u32 width, u32 height,
                                                                            void** nativeBuffer) noexcept {
        (void)width; (void)height;
        if (nativeBuffer) *nativeBuffer = nullptr;
        return Status{Errc::NotSupported, "backend sem alvo compartilhado com o encoder"};
    }

    /// Executa `fn(ctx)` quando a GPU concluir o frame que está sendo gravado
    /// agora. É como a camada de mídia devolve o buffer ao decoder no momento
    /// certo: nem antes (frame rasgado), nem muito depois (decoder travado).
    virtual void defer_until_gpu_done(void (*fn)(void*), void* ctx) noexcept = 0;

    // --- Sincronização e medição ----------------------------------------------
    virtual void wait_idle() noexcept = 0;

    /// 1.0.9: read-only, never waits, no side effects. True while commands
    /// already submitted to the GPU (frames, uploads, export work) have not
    /// finished. Engine::detach_surface uses it to keep the UI thread out of a
    /// device-wide wait. Default false = the previous synchronous behavior.
    [[nodiscard]] virtual bool has_pending_gpu_work() const noexcept { return false; }

    /// Export-only retirement proof, without waiting for the entire device.
    /// Covers normal submissions AND auxiliary uploads, including no-frame
    /// initialization. Caller excludes new GPU work from first poll through
    /// retirement. An unknown implementation must retain resources.
    /// completedFailure reports an already terminal command's original error
    /// separately from the proof; completion must never turn failure into Ok.
    [[nodiscard]] virtual Status poll_export_work(Status* completedFailure = nullptr) noexcept {
        if (completedFailure) *completedFailure = OkStatus;
        return Status{Errc::Timeout, "backend sem prova de conclusao do export"};
    }

    /// Export (quadro offscreen): enviar cada passe num envio próprio, com a
    /// CPU esperando a GPU entre eles. Só para o driver que reseta a GPU quando
    /// um envio passa de ~2 s (Qualcomm KGSL num quadro 3D pesado). Desligado,
    /// o quadro inteiro vai num envio e a CPU já grava o próximo. O backend
    /// liga sozinho depois de um dispositivo perdido no export deste aparelho;
    /// o motor liga quando mede um quadro longo num driver que precisa disso.
    /// 1.0.7.1: `passes` = passes por envio quando ligado (1 = o mais fino;
    /// o motor usa 8 como prevenção em projeto 3D e 1 depois de um estouro).
    virtual void set_export_pass_split(bool split, u32 passes = 1) noexcept { (void)split; (void)passes; }
    [[nodiscard]] virtual bool export_pass_split() const noexcept { return false; }
    /// Passes por envio no export (0 = desligado).
    [[nodiscard]] virtual u32 export_pass_budget() const noexcept { return 0; }

    /// Número do último frame submetido (o `FrameBegin::frameNumber` dele).
    /// 0 = nenhum / backend sem essa noção.
    [[nodiscard]] virtual u64 last_submitted_frame() const noexcept { return 0; }
    /// Espera a GPU concluir UM frame já submetido — o fence dele, não a fila
    /// inteira. É o que deixa o export ler os planos do quadro N enquanto a
    /// GPU já trabalha no N+1. Frame já reciclado = concluído (o begin_frame
    /// esperou o fence dele). Ao concluir, libera as referências adiadas dos
    /// frames concluídos até ele; o decoder não precisa de uma nova submissão
    /// para recuperar seus buffers. Chamar sob a mesma exclusão do render.
    /// Timeout zero é uma consulta sem bloqueio. Sem fence por frame o
    /// fallback não pode garantir conclusão: retorna Timeout nesse caso.
    [[nodiscard]] virtual Status wait_frame(u64 frameNumber, u64 timeoutNs) noexcept {
        (void)frameNumber;
        if (timeoutNs == 0) return Status{Errc::Timeout};
        wait_idle();
        return OkStatus;
    }

    /// Tempos de GPU do frame mais recente já concluído. `out` é preenchido
    /// até `capacity`; devolve quantos. Zero quando o aparelho não mede.
    [[nodiscard]] virtual u32 read_gpu_timings(GpuTiming* out, u32 capacity,
                                               f32* totalMs) noexcept = 0;

    [[nodiscard]] virtual bool is_device_lost() const noexcept = 0;
    /// A recording failure may poison tracked resource layouts while the
    /// device is still alive. Reinitialize only after pending work is drained.
    [[nodiscard]] virtual bool requires_reinitialization() const noexcept { return is_device_lost(); }
    /// Under the render lock. Timeout zero polls without blocking the UI.
    /// Live-device fault backends must cover ALL earlier queue submissions.
    [[nodiscard]] virtual Status prepare_reinitialization(u64 timeoutNs) noexcept {
        (void)timeoutNs;
        return is_device_lost() ? OkStatus : Status{Errc::InvalidState};
    }
    [[nodiscard]] virtual u32  frames_in_flight() const noexcept = 0;
    [[nodiscard]] virtual GpuMemoryStats memory_stats() const noexcept = 0;
    /// Advisory driver snapshot. Use independently of allocator-tracked bytes.
    [[nodiscard]] virtual GpuMemoryBudget memory_budget() const noexcept { return {}; }
    /// Optional, failure-only allocation diagnostics. Never changes residency.
    virtual void log_memory_breakdown() noexcept {}

    /// Grava o cache de pipeline. Chamado ao ir para segundo plano — pode
    /// bloquear enquanto o driver serializa, então NUNCA no caminho de frame.
    virtual void save_pipeline_cache() noexcept = 0;

    /// O que aconteceu com o cache de pipeline em disco nesta execução
    /// (relatório de abertura e testes de cache corrompido).
    struct PipelineCacheInfo {
        enum class Load : u8 {
            None = 0,      ///< sem diretório de cache ou backend sem cache
            Missing,       ///< primeira abertura: não havia arquivo
            Loaded,        ///< aceito e entregue ao driver
            Rejected,      ///< corrompido, de outro aparelho/driver ou de outra versão: apagado
            CrashGuard,    ///< a carga anterior derrubou o processo: apagado sem ler
        };
        Load load = Load::None;
        u64  loadedBytes = 0;   ///< tamanho do payload aceito
        u64  savedBytes = 0;    ///< última gravação desta execução
        u32  saves = 0;         ///< gravações feitas (sem pipeline novo, não grava)
    };
    [[nodiscard]] virtual PipelineCacheInfo pipeline_cache_info() const noexcept { return {}; }
};

// Não há `create_default()` aqui de propósito: o núcleo não pode depender de
// Vulkan nem de Metal para compilar. Quem cria o backend é a camada de
// plataforma (JNI, ObjC++, o executável de teste) e o entrega ao `Engine`.

} // namespace aurea
