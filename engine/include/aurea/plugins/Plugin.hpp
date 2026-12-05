// =============================================================================
//  Aurea / plugins / Plugin.hpp
//
//  Plugins de efeito de terceiros: o formato `.aureaplugin`, os limites e o
//  que a interface recebe de cada plugin instalado.
//
//  Um plugin é um ZIP com `plugin.json` e arquivos. Ele acrescenta UM efeito
//  ao navegador (categoria "Plugins"), com a chave estável `plugin.<id>` — a
//  mesma em qualquer aparelho, por isso o projeto salva o efeito como salva um
//  embutido. Dois tipos:
//
//    shader  GLSL 450 escrito pelo autor (`vec4 aurea_main(vec2 uv)`), 1 a 8
//            passes, compilado NO APARELHO (glslang → SPIR-V → API da GPU).
//    stack   uma pilha de efeitos embutidos com valores calculados a partir
//            dos parâmetros do plugin (expressões aritméticas). Sem shader.
//
//  Também se instala um `.fs` do ISF 2.0 (passe único): ele vira um plugin
//  "shader" com cores sRGB (`colorSpace: srgb`) e id `isf.<nome>`.
//
//  A referência completa (todo campo, todo símbolo do cabeçalho, as mensagens
//  de erro) está em docs/plugins/README.md.
// =============================================================================
#pragma once

#include "aurea/core/Types.hpp"
#include "aurea/effects/Parameter.hpp"
#include "aurea/plugins/PluginUi.hpp"

#include <array>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace aurea::plugins {

// --- Limites (e o porquê de cada um está na documentação) ---------------------
// 0.4.6 ("plugin sem limites"): os tetos subiram até onde o aparelho ainda
// aguenta sem travar a GPU ou estourar a memória. O que sobrou é guarda de
// segurança (quadro de teste, memória do script), não limite de criatividade.
inline constexpr u32 kFormatVersion = 1;            ///< "aureaPlugin" dos plugins só de efeito
/// 0.3.4 plugins: formato 2 = painéis, script e permissões (o app lê 1 e 2).
inline constexpr u32 kFormatVersionV2 = 2;
/// Formato 3: curva, degradê, imagem de outra camada, histórico, áudio, script por
/// quadro, interface em árvore e os lugares novos. O app lê 1, 2 e 3.
inline constexpr u32 kFormatVersionV3 = 3;
inline constexpr f64 kFormatVersionV32 = 3.2;
/// Format 3.2. One simulation owns two packed 16-byte GPU storage arrays.
inline constexpr u32 kMaxComputeBuffers = 8;
inline constexpr u32 kMaxComputePasses = 4;
inline constexpr u32 kComputeElementBytes = 16;
inline constexpr u32 kMaxComputeStorageBytes = 4u << 20;
inline constexpr u32 kMaxComputeStepsPerFrame = 4;
inline constexpr u32 kMaxComputeCheckpointInterval = 600;
inline constexpr u32 kMaxComputeUniformParams = 255;
/// Vec4 que cada tipo ocupa no bloco de parâmetros: 64 amostras e 32 cores.
inline constexpr u32 kCurveSlots = 16;
inline constexpr u32 kGradientSlots = 32;
inline constexpr u32 kCurveSamples = kCurveSlots * 4;
/// Script por quadro: passos, tempo e memória de UMA chamada, e quantas falhas
/// seguidas desligam o script até o app reabrir (o quadro segue sem ele).
inline constexpr u64 kFrameScriptMaxSteps = 500000;
inline constexpr u32 kFrameScriptMaxMs = 8;
inline constexpr u64 kFrameScriptMaxHeap = 8ull << 20;
inline constexpr u32 kFrameScriptMaxFailures = 3;
inline constexpr u32 kMaxParams = 1024;          ///< "stack" e "audio" (é o teto de read_effect)
/// Shader: o bloco de 4 KB (cabeçalho de 64 bytes + 16 por parâmetro).
inline constexpr u32 kMaxShaderParams = 252;
/// "shader3d": o mesmo bloco com os 1008 bytes da cena.
inline constexpr u32 kMaxShader3dParams = 189;
inline constexpr u32 kSceneDepthUniformSlots = 5;   ///< inverse projection (mat4) and camera origin/availability (vec4)
/// Formato 3.1, parameterStorage: texture. Cada texel carrega um vec4.
inline constexpr u32 kTextureParamWidth = 256;
inline constexpr u32 kMaxTextureParamSlots = 1024;
inline constexpr u32 kMaxPasses = 32;
inline constexpr u32 kMaxPassInputs = 11;           ///< entradas nomeadas + texturas do pacote, além da fonte
/// 0.4.6: imagens do pacote amarradas como sampler2D ("textures": o getFile do GLSL).
inline constexpr u32 kMaxTextures = 8;
inline constexpr usize kMaxTextureBytes = 64ull << 20;   ///< arquivo de imagem no pacote
inline constexpr u32 kMaxTextureSide = 8192;
inline constexpr u32 kMaxStackSteps = 64;
inline constexpr u32 kMaxEnumOptions = 256;
inline constexpr usize kMaxShaderBytes = 1024 * 1024; ///< por arquivo de shader
inline constexpr usize kMaxManifestBytes = 4u << 20;
inline constexpr u64 kMaxPackageBytes = 512ull << 20;
/// Soma descompactada de um pacote (contra zip-bomb: 512 MB podem inflar sem fim).
inline constexpr u64 kMaxUnpackedBytes = 1ull << 30;
inline constexpr f32 kMaxMargin = 4096.0f;           ///< px da camada
inline constexpr u32 kTestRenderSize = 256;          ///< prévia de teste na instalação
inline constexpr f32 kTestRenderBudgetMs = 1000.0f;  ///< teto do quadro de teste (guarda contra travar a GPU)
/// 0.3.1: parâmetros "layer" (câmera/nulo/luz ligados ao plugin 3D).
inline constexpr u32 kMaxLayerParams = 8;

/// Prefixo da chave do efeito: "plugin." + id.
inline constexpr std::string_view kEffectKeyPrefix = "plugin.";
/// Categoria do efeito no catálogo (a categoria do plugin aparece dentro dela).
inline constexpr const char* kCatalogCategory = "Plugins";

/// Texto por idioma, na ordem declarada. Um texto simples no plugin.json vira
/// uma entrada só com idioma "*" (vale para todos).
using LocalizedText = std::vector<std::pair<std::string, std::string>>;

/// O texto no idioma pedido: exato, senão "en", senão "pt-BR", senão "*",
/// senão o primeiro declarado.
[[nodiscard]] std::string localized(const LocalizedText& text, std::string_view locale);

/// 0.3.4 plugins: `Panel` = plugin sem efeito (só interface e script).
enum class Kind : u8 { Shader = 0, Stack, Panel, Audio };
struct AudioGraph;
struct AudioProgram;
enum class ColorSpace : u8 { Linear = 0, Srgb };
enum class ParamKind : u8 { Float = 0, Int, Bool, Enum, Color, Point, Angle, Layer, Curve, Gradient, LayerImage };

/// Que camadas um parâmetro "layer" aceita (bits; 0 = qualquer uma). Os mesmos
/// bits viram as flags kParamRef* da declaração do efeito (Parameter.hpp).
inline constexpr u16 kAcceptCamera = 1u << 0;
inline constexpr u16 kAcceptNull = 1u << 1;
inline constexpr u16 kAcceptLight = 1u << 2;

[[nodiscard]] const char* kind_name(Kind k) noexcept;
[[nodiscard]] const char* param_kind_name(ParamKind k) noexcept;

/// Um parâmetro declarado em plugin.json.
struct ParamDecl {
    std::string id;
    ParamKind kind = ParamKind::Float;
    LocalizedText label;
    /// Padrão já na unidade do motor: cor em RGBA LINEAR (o plugin.json declara
    /// sRGB, como um seletor de cor), ponto relativo ao tamanho da camada,
    /// ângulo em graus, enum = índice, bool = 0/1.
    f32 def[4]{0, 0, 0, 1};
    f32 min = 0.0f;
    f32 max = 1.0f;
    std::vector<LocalizedText> options;   ///< enum
    bool animatable = true;
    /// "layer": tipos aceitos (kAccept*; 0 = qualquer camada).
    u16 accept = 0;
    u32 visibleIfParam = kInvalidIndex;
    f32 visibleIfValue = 0.0f;
};

struct PresetAssignment {
    u32 param = 0;
    std::array<f32, 4> value{};
};

struct PresetDecl {
    std::string id;
    LocalizedText name;
    std::vector<PresetAssignment> values;
};

/// Um passe de um plugin "shader".
/// 0.4.6 ("textures", o getFile do GLSL): uma imagem do pacote amarrada como
/// sampler2D em todos os passes. O motor decodifica uma vez e guarda na GPU.
struct TextureDecl {
    std::string name;     ///< nome do sampler no GLSL
    std::string file;     ///< arquivo no pacote (.png/.jpg/.jpeg)
    bool data = false;    ///< "colorSpace": "data" = bytes crus (LUT, ruído, máscara, mapa)
    u8 filter = 0;        ///< 0 linear, 1 nearest
    u8 wrap = 0;          ///< 0 clamp, 1 repeat, 2 mirror
};

struct PassDecl {
    std::string shader;    ///< arquivo no pacote (relativo à raiz)
    std::string target;    ///< textura intermediária; vazio = saída (último passe)
    f32 scale = 1.0f;      ///< resolução relativa à imagem da camada (0,125..1)
    /// Entradas nomeadas (sampler no shader → "source" ou o target de um passe anterior).
    std::vector<std::pair<std::string, std::string>> inputs;
};

enum class ComputeBufferType : u8 { Vec4, Uvec4 };

struct ComputeBufferDecl {
    std::string name;
    ComputeBufferType type = ComputeBufferType::Vec4;
    u32 count = 0;
    u32 offset = 0;          ///< offset in packed 16-byte elements
};

struct ComputePassDecl {
    std::string shader;
    u32 workgroupSize = 64;
    u32 elements = 0;        ///< invocations allowed to run author code
    u32 readerMask = 0;
    u32 writerMask = 0;
};

struct ComputeDecl {
    std::vector<ComputeBufferDecl> buffers;
    std::vector<ComputePassDecl> passes;
    u32 storageElements = 0;
    u32 dispatchElements = 0; ///< max buffer length, including lanes that carry data forward
    f32 fixedTimestep = 0.0f; ///< 0 uses frame duration divided by stepsPerFrame
    u32 stepsPerFrame = 1;
    u32 checkpointInterval = 30;
    bool resetOnParameterChange = true;

    [[nodiscard]] bool enabled() const noexcept { return !passes.empty(); }
};

/// Um valor de um parâmetro de efeito embutido num plugin "stack": número
/// fixo ou expressão sobre os parâmetros do plugin, por componente.
struct StackValue {
    std::string param;                    ///< id do parâmetro do embutido
    std::vector<std::string> components;  ///< texto da expressão de cada componente
};

struct StackStepDecl {
    std::string effect;                   ///< chave do embutido ("aurea.blur.gaussian")
    std::vector<StackValue> set;
};

/// O plugin.json lido e conferido.
struct Manifest {
    u32 format = kFormatVersion;
    bool v31 = false;
    bool textureParameters = false;
    bool v32 = false;
    std::string id;
    std::string version;
    std::string author;
    LocalizedText name;
    LocalizedText description;
    std::string category;
    Kind kind = Kind::Shader;
    std::shared_ptr<const AudioGraph> audioGraph;
    /// 0.3.1, "kind": "shader3d": o shader recebe a câmera da cena e o mundo das
    /// camadas ligadas pelos parâmetros "layer" (docs/plugins/README.md §5).
    bool scene3d = false;
    SceneDepthResolution sceneDepth = SceneDepthResolution::None;
    std::vector<ParamDecl> params;
    std::vector<PresetDecl> presets;
    std::vector<PassDecl> passes;
    ComputeDecl compute;
    std::vector<TextureDecl> textures;   ///< 0.4.6: imagens do pacote (todos os passes)
    bool history = false;                ///< "uses": o quadro anterior (sampler aurea_history)
    bool audio = false;                  ///< "uses": o som da camada (aurea_audio)
    std::string frameScript;             ///< .js puro com `onFrame(f)`: muda parâmetros por quadro
    f32 margin = 0.0f;
    ColorSpace colorSpace = ColorSpace::Linear;
    std::vector<StackStepDecl> stack;
    // 0.3.4 plugins (formato 2): interface, script e permissões.
    std::string script;               ///< arquivo .js no pacote (vazio = sem script)
    Permissions permissions;
    UiDecl ui;
    StringTable strings;
};

/// O que a interface recebe de um plugin instalado (Engine::list_plugins).
struct PluginInfo {
    std::string id;
    std::string version;
    std::string author;
    Kind kind = Kind::Shader;
    bool scene3d = false;           ///< "shader3d" (câmera e camadas ligadas)
    std::string category;
    LocalizedText names;
    LocalizedText descriptions;
    std::string effectKey;          ///< "plugin.<id>"
    u32 effectTypeId = 0;           ///< FNV-1a 32 da chave (o id do efeito no projeto)
    std::string directory;          ///< pasta instalada
    bool ok = false;                ///< registrado e disponível no catálogo
    std::string errorCode;          ///< estável ("shader_compile", "manifest"...); vazio = ok
    std::string error;              ///< mensagem para a pessoa (pt-BR)
    std::vector<ParamDecl> params;  ///< rótulos por idioma para o painel
    u32 passCount = 0;
    f32 testRenderMs = -1.0f;       ///< medido na instalação (-1 = não medido nesta sessão)
    // 0.3.4 plugins
    u32 format = kFormatVersion;
    std::string script;             ///< arquivo do script (vazio = sem script)
    Permissions permissions;        ///< o que o plugin PEDE
    u32 granted = 0;                ///< o que a pessoa CONCEDEU (kPerm*)
    /// Desligado: painéis e ações somem e o script não roda. O efeito do plugin
    /// (se houver) continua no catálogo — projetos que o usam não mudam.
    bool enabled = true;
    UiDecl ui;
    StringTable strings;
    u64 generation = 0;             ///< muda a cada instalação/recarga (o runtime do script recria)
};

/// `id` válido: [a-z0-9._-]{3,64}, sem começar/terminar em ponto, sem "..".
[[nodiscard]] bool valid_plugin_id(std::string_view id) noexcept;
/// "x.y.z" (cada parte 0..99999). Falso = malformado.
[[nodiscard]] bool parse_version(std::string_view text, u32 (&out)[3]) noexcept;
/// <0, 0, >0 como strcmp. Versões malformadas comparam como 0.0.0.
[[nodiscard]] int compare_versions(std::string_view a, std::string_view b) noexcept;

/// Os plugins em JSON (a lista que as pontes devolvem à interface).
[[nodiscard]] std::string to_json(const std::vector<PluginInfo>& plugins);

} // namespace aurea::plugins
