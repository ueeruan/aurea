// =============================================================================
//  Aurea / plugins / PluginInternal.hpp
//
//  As peças internas do sistema de plugins: leitura do plugin.json, conversão
//  do ISF, geração do cabeçalho GLSL e os dois tipos de efeito.
// =============================================================================
#pragma once

#include "aurea/effects/EffectRegistry.hpp"
#include "aurea/plugins/Plugin.hpp"
#include "aurea/plugins/AudioDsp.hpp"
#include "aurea/render/RuntimeShaders.hpp"
#include "PluginExpr.hpp"

#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace aurea::json {
struct Value;
class Writer;
} // namespace aurea::json

namespace aurea::plugins {

// --- plugin.json ---------------------------------------------------------------
/// Texto por idioma (texto simples ou objeto idioma → texto). Falso = `error`.
[[nodiscard]] bool read_localized(const json::Value* v, LocalizedText& out, const char* field, usize maxChars, bool required,
                                  std::string& error);
/// 0.3.4 plugins: "script", "permissions", "strings" e "ui" (PluginUiManifest.cpp).
/// Formato 1 com esses campos = recusa (pedem "aureaPlugin": 2).
[[nodiscard]] bool parse_manifest_v2(const json::Value& root, Manifest& m, u32 format, std::string& error);
/// A parte da interface/permissões de um plugin na lista em JSON.
void write_v2_json(json::Writer& w, const PluginInfo& p);
/// Lê e confere o plugin.json. Falso = recusado; `error` diz o campo e o motivo.
[[nodiscard]] bool parse_manifest(std::string_view json, Manifest& out, std::string& error);
/// Serializa de volta (o ISF convertido grava o plugin.json que gerou).
[[nodiscard]] std::string manifest_json(const Manifest& m);
/// Nome que o GLSL aceita e que não colide com o cabeçalho do motor.
[[nodiscard]] bool valid_shader_identifier(std::string_view name) noexcept;

// --- ISF -------------------------------------------------------------------------
/// Um `.fs` do ISF 2.0 vira um plugin "shader" de passe único com cores sRGB.
/// `shaderFile`/`shaderText` é o arquivo GLSL gerado (o corpo do ISF com as
/// macros de compatibilidade). Falso = recusado (`error`).
[[nodiscard]] bool isf_to_plugin(std::string_view fileName, std::string_view source, Manifest& manifest,
                                 std::string& shaderFile, std::string& shaderText, std::string& error);

// --- GLSL ------------------------------------------------------------------------
/// O cabeçalho fixo que o motor põe antes do arquivo do autor, para o passe
/// `pass` (documentado símbolo a símbolo em docs/plugins/README.md).
[[nodiscard]] std::string shader_header(const Manifest& m, u32 pass, bool computeAvailable = true);
/// O `main` que o motor põe depois do arquivo do autor.
[[nodiscard]] std::string shader_footer(const Manifest& m, u32 pass);
/// Compila o passe (cabeçalho + arquivo + main) para SPIR-V. O erro sai como
/// "arquivo:linha: mensagem" do glslang.
[[nodiscard]] bool compile_pass(const Manifest& m, u32 pass, std::string_view userSource, std::vector<u32>& spirv,
                                std::string& error, bool computeAvailable = true);
/// Compute kernels are assembled by the motor with private, bounded SSBO access.
[[nodiscard]] bool compile_compute_pass(const Manifest& m, u32 pass, std::string_view userSource, std::vector<u32>& spirv,
                                        std::string& error);
[[nodiscard]] std::string compute_shader_header(const Manifest& m, u32 pass);
[[nodiscard]] std::string compute_shader_footer(const Manifest& m);
/// Limits uploaded code to statically bounded control flow and instruction counts.
[[nodiscard]] bool validate_compute_spirv(std::span<const u32> spirv, std::string& error, u32* invocationCost = nullptr);

// --- Efeitos ---------------------------------------------------------------------
/// Um passo de pilha já compilado: o embutido e, por parâmetro dele, a
/// expressão de cada componente (ou a cópia de um vetor do plugin).
struct CompiledStackValue {
    u32 param = 0;                 ///< índice do parâmetro no embutido
    ParamType type = ParamType::Float;
    u32 components = 1;
    Expr expr[4];
    i32 copySlot = -1;             ///< >= 0: copia o valor inteiro do parâmetro do plugin
};
struct CompiledStackStep {
    EffectTypeId type = 0;
    const Effect* effect = nullptr;            ///< embutido (vivo enquanto o registro viver)
    const ParameterRegistry* params = nullptr;
    std::vector<CompiledStackValue> values;
};

/// Confere e compila a pilha contra os embutidos de `registry`.
[[nodiscard]] bool compile_stack(const Manifest& m, const EffectRegistry& registry,
                                 std::vector<CompiledStackStep>& out, std::string& error);

/// 0.4.6: uma imagem do pacote ("textures"), decodificada uma vez em RGBA8.
struct PluginImage {
    u32 width = 0, height = 0;
    std::vector<u8> rgba;   ///< RGBA8, linha a linha
    u64 key = 0;            ///< identidade do conteúdo (cache de textura do renderer)
    bool srgb = false;      ///< a GPU lineariza ao amostrar (cor num plugin linear)
};
using PluginImages = std::vector<std::shared_ptr<const PluginImage>>;
/// Decodifica `file` (PNG/JPG) para RGBA8. Falso = `error` diz o motivo.
[[nodiscard]] bool decode_plugin_image(const std::string& path, const std::string& pluginId, const TextureDecl& decl,
                                       bool srgbPlugin, PluginImage& out, std::string& error);
/// Quantos vec4 de parâmetro o bloco `aurea` declara (≥ 1: GLSL não aceita array vazio).
[[nodiscard]] inline u32 param_slot_size(const ParamDecl& p) noexcept {
    return p.kind == ParamKind::Curve ? kCurveSlots : p.kind == ParamKind::Gradient ? kGradientSlots : 1u;
}
[[nodiscard]] inline u32 preset_component_count(ParamKind kind) noexcept {
    switch (kind) {
        case ParamKind::Layer: case ParamKind::LayerImage: case ParamKind::Curve: case ParamKind::Gradient: return 0;
        case ParamKind::Color: return 4;
        case ParamKind::Point: return 2;
        default: return 1;
    }
}
/// Primeiro vec4 do parâmetro `index` (igual ao índice se não há curva nem degradê).
[[nodiscard]] inline u32 param_slot_at(const Manifest& m, u32 index) noexcept {
    u32 slot = 0;
    for (u32 i = 0; i < index && i < m.params.size(); ++i) slot += param_slot_size(m.params[i]);
    return slot;
}
[[nodiscard]] inline u32 param_slots(const Manifest& m) noexcept {
    const u32 used = param_slot_at(m, static_cast<u32>(m.params.size())) + (m.audio ? 1u : 0u);
    return used ? used : 1u;
}
[[nodiscard]] inline bool compute_param(const ParamDecl& p) noexcept {
    return p.kind != ParamKind::Layer && p.kind != ParamKind::LayerImage &&
           p.kind != ParamKind::Curve && p.kind != ParamKind::Gradient;
}
[[nodiscard]] inline u32 compute_param_slots(const Manifest& m) noexcept {
    u32 slots = 0;
    for (const ParamDecl& p : m.params) if (compute_param(p)) ++slots;
    return slots ? slots : 1u;
}
/// Samplers que o formato 3 acrescenta depois das entradas e das texturas do pacote.
[[nodiscard]] inline u32 extra_samplers(const Manifest& m) noexcept {
    u32 n = (m.history ? 1u : 0u) + (m.audio ? 1u : 0u) + (m.textureParameters ? 1u : 0u);
    if (m.sceneDepth != SceneDepthResolution::None) ++n;
    for (const ParamDecl& p : m.params) n += p.kind == ParamKind::LayerImage;
    return n;
}

[[nodiscard]] inline u32 shader_param_limit(const Manifest& m) noexcept {
    if (m.textureParameters) return kMaxTextureParamSlots;
    if (!m.scene3d) return kMaxShaderParams;
    return kMaxShader3dParams - (m.sceneDepth == SceneDepthResolution::None ? 0u : kSceneDepthUniformSlots);
}

/// O efeito de um plugin "shader": um `ShaderId` dinâmico por passe.
[[nodiscard]] std::unique_ptr<Effect> make_shader_effect(const Manifest& m, std::vector<ShaderId> passShaders,
                                                         PluginImages images = {}, std::string frameSource = {});
/// O efeito de um plugin "stack".
[[nodiscard]] std::unique_ptr<Effect> make_stack_effect(const Manifest& m, std::vector<CompiledStackStep> steps);
[[nodiscard]] std::unique_ptr<Effect> make_audio_effect(const Manifest& m, std::shared_ptr<const AudioProgram> program);

/// A chave do efeito ("plugin.<id>").
[[nodiscard]] inline std::string effect_key(std::string_view id) { return std::string(kEffectKeyPrefix) + std::string(id); }

/// sRGB (0..1) → linear, e o inverso (cores do plugin.json e do ISF).
[[nodiscard]] f32 srgb_to_linear(f32 c) noexcept;
[[nodiscard]] f32 linear_to_srgb(f32 c) noexcept;

} // namespace aurea::plugins
