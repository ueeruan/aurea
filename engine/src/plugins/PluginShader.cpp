// =============================================================================
//  O cabeçalho GLSL dos plugins "shader" e a compilação de cada passe.
//
//  O autor escreve só `vec4 aurea_main(vec2 uv)`. O motor junta três trechos,
//  cada um com o próprio nome nas mensagens de erro:
//
//    "aurea_header"   #version 450, bindings, samplers, o bloco de uniforms,
//                     uma macro por parâmetro e as funções de apoio;
//    "<arquivo>"      o arquivo do autor (as linhas dele numeram de 1);
//    "aurea_main"     void main(){ o_color = aurea_main(v_uv); } (+ conversão
//                     de volta do sRGB no último passe, e NaN vira 0).
//
//  ESTE CABEÇALHO É CONTRATO. Mudar um nome ou o layout do bloco quebra
//  plugin publicado; acrescentar símbolo novo é seguro. A referência de cada
//  símbolo está em docs/plugins/README.md ("A interface do shader").
// =============================================================================
#include "PluginInternal.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdio>
#include <unordered_map>

namespace aurea::plugins {

namespace {

// As funções de apoio (escritas para o motor; nenhuma vem de outro app).
constexpr const char* kHelpers = R"GLSL(
const float AUREA_PI = 3.14159265358979323846;
float aurea_srgb_to_linear(float c) { return c <= 0.04045 ? c / 12.92 : pow((c + 0.055) / 1.055, 2.4); }
float aurea_linear_to_srgb(float c) { c = max(c, 0.0); return c <= 0.0031308 ? c * 12.92 : 1.055 * pow(c, 1.0 / 2.4) - 0.055; }
vec3 aurea_srgb_to_linear(vec3 c) { return vec3(aurea_srgb_to_linear(c.r), aurea_srgb_to_linear(c.g), aurea_srgb_to_linear(c.b)); }
vec3 aurea_linear_to_srgb(vec3 c) { return vec3(aurea_linear_to_srgb(c.r), aurea_linear_to_srgb(c.g), aurea_linear_to_srgb(c.b)); }
float aurea_luma(vec3 c) { return dot(c, vec3(0.2126, 0.7152, 0.0722)); }
vec4 aurea_unpremultiply(vec4 c) { return c.a > 1e-5 ? vec4(c.rgb / c.a, c.a) : vec4(0.0); }
vec4 aurea_premultiply(vec4 c) { return vec4(c.rgb * c.a, c.a); }
float aurea_hash(vec2 p) {
    vec3 q = fract(vec3(p.xyx) * 0.1031);
    q += dot(q, q.yzx + 33.33);
    return fract((q.x + q.y) * q.z);
}
vec2 aurea_hash2(vec2 p) {
    vec3 q = fract(vec3(p.xyx) * vec3(0.1031, 0.1030, 0.0973));
    q += dot(q, q.yzx + 33.33);
    return fract((q.xx + q.yz) * q.zy);
}
float aurea_noise(vec2 p) {
    vec2 i = floor(p), f = fract(p);
    vec2 u = f * f * (3.0 - 2.0 * f);
    float a = aurea_hash(i), b = aurea_hash(i + vec2(1.0, 0.0));
    float c = aurea_hash(i + vec2(0.0, 1.0)), d = aurea_hash(i + vec2(1.0, 1.0));
    return mix(mix(a, b, u.x), mix(c, d, u.x), u.y);
}
float aurea_fbm(vec2 p, int octaves) {
    float sum = 0.0, amp = 0.5, norm = 0.0;
    for (int k = 0; k < 8; ++k) {
        if (k >= octaves) break;
        sum += amp * aurea_noise(p);
        norm += amp;
        p = p * 2.03 + vec2(17.1, 9.7);
        amp *= 0.5;
    }
    return norm > 0.0 ? sum / norm : 0.0;
}
vec2 aurea_px_to_uv(vec2 px) { return px * aurea.layer.zw * aurea.resolution.zw; }
vec2 aurea_uv_to_px(vec2 uv) { return uv / max(aurea.layer.zw * aurea.resolution.zw, vec2(1e-8)); }
vec2 aurea_layer_uv(vec2 uv) { return (aurea.region.xy + uv * aurea.region.zw) / max(aurea.layer.xy, vec2(1.0)); }
vec2 aurea_uv_from_layer(vec2 layerUv) { return (layerUv * aurea.layer.xy - aurea.region.xy) / max(aurea.region.zw, vec2(1e-6)); }
vec4 aurea_main(vec2 uv);
)GLSL";

// 0.3.1, plugins "shader3d": a câmera da cena e as camadas ligadas (nulo,
// câmera, luz). Só entram no cabeçalho dos plugins 3D: o dos outros não muda.
constexpr const char* kHelpers3D = R"GLSL(
bool aurea_layer_valid(int i) { return aurea.layerPos[i].w > 0.5; }
mat4 aurea_layer_matrix(int i) { return aurea.layerWorld[i]; }
vec3 aurea_layer_position(int i) { return aurea.layerPos[i].xyz; }
vec3 aurea_layer_axis(int i, int a) { return normalize(aurea.layerWorld[i][a].xyz); }
int aurea_layer_kind(int i) { return int(aurea.layerInfo[i].x + 0.5); }
float aurea_layer_fov(int i) { return aurea.layerInfo[i].y; }
vec3 aurea_camera_position() { return aurea.camera.xyz; }
vec3 aurea_camera_right() { return vec3(aurea.view[0].x, aurea.view[1].x, aurea.view[2].x); }
vec3 aurea_camera_down() { return vec3(aurea.view[0].y, aurea.view[1].y, aurea.view[2].y); }
vec3 aurea_camera_forward() { return vec3(aurea.view[0].z, aurea.view[1].z, aurea.view[2].z); }
vec2 aurea_comp_px(vec2 uv) {
    vec4 q = aurea.compFromLayer * vec4(aurea.region.xy + uv * aurea.region.zw, 0.0, 1.0);
    return q.xy / (abs(q.w) > 1e-6 ? q.w : 1.0);
}
void aurea_ray(vec2 uv, out vec3 ro, out vec3 rd) {
    vec2 n = aurea_comp_px(uv) * 2.0 * aurea.comp.zw - 1.0;
    float t = tan(aurea.lens.x * 0.5);
    ro = aurea.camera.xyz;
    rd = normalize(aurea_camera_right() * (n.x * aurea.lens.z * t) + aurea_camera_down() * (n.y * t) + aurea_camera_forward());
}
vec3 aurea_world_to_comp(vec3 p) {
    vec4 q = aurea.compFromWorld * vec4(p, 1.0);
    return vec3(q.xy / (abs(q.w) > 1e-6 ? q.w : 1e-6), q.w);
}
vec3 aurea_world_to_view(vec3 p) { return (aurea.view * vec4(p, 1.0)).xyz; }
)GLSL";

constexpr const char* kHelpersSceneDepth = R"GLSL(
bool aurea_depth_valid() { return aurea.aurea_depthCamera.w > 0.5; }
bool aurea_sample_surface(vec2 uv, out vec3 world) {
    world = vec3(0.0);
    if (!AUREA_DEPTH_VALID || any(lessThan(uv, vec2(0.0))) || any(greaterThanEqual(uv, vec2(1.0))))
        return false;
    ivec2 size = textureSize(aurea_scene_depth_map, 0);
    ivec2 pixel = clamp(ivec2(uv * vec2(size)), ivec2(0), size - 1);
    float depth = texelFetch(aurea_scene_depth_map, pixel, 0).r;
    if (!(depth > 0.0)) return false;
    vec2 ndc = (vec2(pixel) + 0.5) * (2.0 / vec2(size)) - 1.0;
    vec4 p = aurea.aurea_depthWorldFromClip * vec4(ndc, depth, 1.0);
    if (!(abs(p.w) > 1e-12)) return false;
    world = p.xyz / p.w;
    return true;
}
vec3 aurea_world_pos(vec2 uv) {
    vec3 world;
    aurea_sample_surface(aurea_comp_px(uv) * aurea.comp.zw, world);
    return world;
}
float aurea_depth(vec2 uv) {
    vec3 world;
    return aurea_sample_surface(aurea_comp_px(uv) * aurea.comp.zw, world)
        ? length(world - aurea.aurea_depthCamera.xyz) : AUREA_DEPTH_SKY;
}
vec3 aurea_normal(vec2 uv) {
    if (!AUREA_DEPTH_VALID) return vec3(0.0);
    vec2 position = aurea_comp_px(uv) * aurea.comp.zw;
    vec2 step = 1.0 / vec2(textureSize(aurea_scene_depth_map, 0));
    vec3 c, x, y;
    if (!aurea_sample_surface(position, c) ||
        !aurea_sample_surface(position + vec2(step.x, 0.0), x) ||
        !aurea_sample_surface(position + vec2(0.0, step.y), y)) return vec3(0.0);
    vec3 eye = aurea.aurea_depthCamera.xyz - c;
    float limit = 0.05 * max(length(eye), 1.0);
    if (length(x - c) > limit || length(y - c) > limit) return vec3(0.0);
    vec3 n = cross(x - c, y - c);
    float area = dot(n, n);
    if (!(area > 1e-12)) return vec3(0.0);
    return n * inversesqrt(area) * (dot(n, eye) < 0.0 ? -1.0 : 1.0);
}
)GLSL";

// Formato 3: só entram no cabeçalho de quem usa (o dos outros não muda, e o cache de SPIR-V segue valendo).
constexpr const char* kHelpersCurve = R"GLSL(
float aurea_curve_at(int first, float t) {
    float x = clamp(t, 0.0, 1.0) * 63.0;
    int i = int(floor(x)), j = min(i + 1, 63);
    float a = aurea_param_at(first + i / 4)[i % 4], b = aurea_param_at(first + j / 4)[j % 4];
    return mix(a, b, x - float(i));
}
)GLSL";
constexpr const char* kHelpersGradient = R"GLSL(
vec4 aurea_gradient_at(int first, float t) {
    float x = clamp(t, 0.0, 1.0) * 31.0;
    int i = int(floor(x)), j = min(i + 1, 31);
    return mix(aurea_param_at(first + i), aurea_param_at(first + j), x - float(i));
}
)GLSL";

std::string param_ref(const Manifest& m, u32 slot) {
    const std::string index = std::to_string(slot);
    return m.textureParameters ? "aurea_param_at(" + index + ")" : "aurea.params[" + index + "]";
}

std::string param_macro(const ParamDecl& p, const std::string& ref) {
    switch (p.kind) {
        case ParamKind::Color: return ref;
        case ParamKind::Point: return "(" + ref + ".xy)";
        default: return "(" + ref + ".x)";
    }
}

constexpr usize kMaxSimulationSourceBytes = 128u << 10;

bool check_simulation_source(std::string_view source, bool kernel, std::string& error) {
    if (source.size() > kMaxSimulationSourceBytes) {
        error = "shader compute maior que 128 KiB";
        return false;
    }
    const auto letter = [](char c) { return std::isalpha(static_cast<unsigned char>(c)) || c == '_'; };
    const auto identifier = [&](char c) { return letter(c) || std::isdigit(static_cast<unsigned char>(c)); };
    for (usize i = 0; i < source.size();) {
        if (source.substr(i, 2) == "//") {
            const usize next = source.find('\n', i + 2);
            i = next == std::string_view::npos ? source.size() : next + 1;
            continue;
        }
        if (source.substr(i, 2) == "/*") {
            const usize next = source.find("*/", i + 2);
            i = next == std::string_view::npos ? source.size() : next + 2;
            continue;
        }
        const char c = source[i];
        if (c == '#' && !kernel) {
            const usize mark = i++;
            while (i < source.size() && (source[i] == ' ' || source[i] == '\t')) ++i;
            const usize first = i;
            while (i < source.size() && identifier(source[i])) ++i;
            const std::string_view directive = source.substr(first, i - first);
            if (directive == "if" || directive == "ifdef" || directive == "ifndef" ||
                directive == "elif" || directive == "else" || directive == "endif") continue;
            i = mark;
        }
        if (c == '#' || c == '\\' || c == '\0') {
            error = "shader compute: diretiva ou caractere nao permitido";
            return false;
        }
        if (!letter(c)) { ++i; continue; }
        const usize first = i++;
        while (i < source.size() && identifier(source[i])) ++i;
        const std::string_view word = source.substr(first, i - first);
        static constexpr std::string_view kRestricted[] = {
            "layout", "uniform", "buffer", "shared", "restrict", "coherent", "volatile", "writeonly",
            "readonly", "barrier", "memoryBarrier", "groupMemoryBarrier", "imageLoad", "imageStore",
            "for", "while", "do",
        };
        if (word.starts_with("aurea_private_") || word.starts_with("AureaPrivate") ||
            word.starts_with("spirv_") || word.starts_with("atomic") || word.starts_with("imageAtomic") ||
            word.starts_with("memoryBarrier") || std::find(std::begin(kRestricted), std::end(kRestricted), word) != std::end(kRestricted)) {
            error = "shader compute: \"" + std::string(word) + "\" nao permitido (use os buffers declarados e operacoes sem lacos)";
            return false;
        }
    }
    return true;
}

std::string compute_buffers_glsl(const Manifest& m, const ComputePassDecl* pass, bool available) {
    std::string h;
    h += available ? "#define AUREA_COMPUTE_VALID 1\n" : "#define AUREA_COMPUTE_VALID 0\n";
    const std::string storage = std::to_string(m.compute.storageElements);
    if (available) {
        h += "layout(set = 0, binding = " + std::to_string(binding::kStorageBuffer) +
             ", std430) readonly buffer AureaPrivatePrevious { uvec4 aurea_private_previous[" + storage + "]; };\n";
        if (pass) {
            h += "layout(set = 0, binding = " + std::to_string(binding::kStorageBuffer1) +
                 ", std430) writeonly buffer AureaPrivateNext { uvec4 aurea_private_next[" + storage + "]; };\n";
        }
    }
    for (u32 i = 0; i < m.compute.buffers.size(); ++i) {
        const ComputeBufferDecl& b = m.compute.buffers[i];
        const bool floating = b.type == ComputeBufferType::Vec4;
        const std::string type = floating ? "vec4" : "uvec4";
        const std::string zero = floating ? "vec4(0.0)" : "uvec4(0u)";
        const std::string count = std::to_string(b.count) + "u";
        const std::string offset = std::to_string(b.offset) + "u";
        h += "const uint aurea_count_" + b.name + " = " + count + ";\n";
        if (!pass || (pass->readerMask & (1u << i))) {
            h += type + " aurea_load_" + b.name + "(uint index) { ";
            if (available) {
                const std::string read = "aurea_private_previous[" + offset + " + index]";
                h += "if (index < " + count + ") return " + (floating ? "uintBitsToFloat(" + read + ")" : read) + "; ";
            }
            h += "return " + zero + "; }\n";
        }
        if (pass && (pass->writerMask & (1u << i))) {
            h += "void aurea_store_" + b.name + "(uint index, " + type + " value) {\n"
                 "    if (index == gl_GlobalInvocationID.x && index < " + count + ") ";
            h += "aurea_private_next[" + offset + " + index] = ";
            h += floating ? "floatBitsToUint(value);\n}\n" : "value;\n}\n";
        }
    }
    return h;
}

// Keep the old fragment header byte-for-byte. The simulation format gets a
// straight-line version of the engine's bounded noise helper.
std::string simulation_fragment_helpers() {
    const std::string_view helpers(kHelpers);
    const usize first = helpers.find("    for (int k");
    const usize after = helpers.find("    return norm", first);
    std::string h(helpers.substr(0, first));
    for (u32 octave = 0; octave < 8; ++octave)
        h += "    if (octaves > " + std::to_string(octave) +
             ") { sum += amp * aurea_noise(p); norm += amp; p = p * 2.03 + vec2(17.1, 9.7); amp *= 0.5; }\n";
    h += helpers.substr(after);
    return h;
}

} // namespace

std::string shader_header(const Manifest& m, u32 pass, bool computeAvailable) {
    const PassDecl& p = m.passes[pass];
    std::string h;
    h.reserve(4096);
    h += "#version 450\n";
    h += "// Cabecalho do motor AUREA para plugins (formato 1). Gerado; o autor nao o edita.\n";
    h += "#define AUREA_PLUGIN 1\n";
    for (u32 i = 0; i < 12; ++i) h += "#define AUREA_TEX" + std::to_string(i) + " " + std::to_string(i) + "\n";
    h += "#define AUREA_PARAMS 12\n#define AUREA_IMG0 13\n#define AUREA_IMG1 14\n#define AUREA_DATA 15\n#define AUREA_DATA1 16\n";
    h += "#define AUREA_PASS_INDEX " + std::to_string(pass) + "\n";
    h += "#define AUREA_PASS_COUNT " + std::to_string(m.passes.size()) + "\n";
    h += std::string("#define AUREA_COLOR_SRGB ") + (m.colorSpace == ColorSpace::Srgb ? "1" : "0") + "\n";
    h += "layout(location = 0) in vec2 v_uv;\n";
    h += "layout(location = 0) out vec4 o_color;\n";
    h += "layout(set = 0, binding = 0) uniform sampler2D aurea_source;\n";
    for (usize i = 0; i < p.inputs.size(); ++i)
        h += "layout(set = 0, binding = " + std::to_string(i + 1) + ") uniform sampler2D " + p.inputs[i].first + ";\n";
    // 0.4.6: as imagens do pacote ("textures") vêm depois das entradas, em
    // todos os passes. getFile(nome) é o próprio sampler (a API que o autor lê).
    for (usize i = 0; i < m.textures.size(); ++i)
        h += "layout(set = 0, binding = " + std::to_string(1 + p.inputs.size() + i) + ") uniform sampler2D "
             + m.textures[i].name + ";\n";
    // Formato 3, depois das imagens do pacote e na mesma ordem em PluginEffects.cpp.
    u32 nextBinding = static_cast<u32>(1 + p.inputs.size() + m.textures.size());
    if (m.history) {
        h += "layout(set = 0, binding = " + std::to_string(nextBinding++) + ") uniform sampler2D aurea_history;\n#define AUREA_HISTORY 1\n";
        if (m.v31) h += "#define u_prev_frame aurea_history\n#define AUREA_HISTORY_VALID (aurea.time.w > 0.5)\n";
    }
    if (m.audio) {
        h += "layout(set = 0, binding = " + std::to_string(nextBinding++) + ") uniform sampler2D aurea_audio_spectrum;\n#define AUREA_AUDIO 1\n";
    }
    for (const ParamDecl& d : m.params)
        if (d.kind == ParamKind::LayerImage)
            h += "layout(set = 0, binding = " + std::to_string(nextBinding++) + ") uniform sampler2D " + d.id + ";\n";
    if (m.textureParameters) {
        h += "layout(set = 0, binding = " + std::to_string(nextBinding++) + ") uniform sampler2D aurea_param_data;\n";
        const std::string width = std::to_string(kTextureParamWidth);
        h += "vec4 aurea_param_at(int i) { return texelFetch(aurea_param_data, ivec2(i % " + width
             + ", i / " + width + "), 0); }\n";
    }
    const bool sceneDepth = m.sceneDepth != SceneDepthResolution::None;
    if (sceneDepth)
        h += "layout(set = 0, binding = " + std::to_string(nextBinding) + ") uniform sampler2D aurea_scene_depth_map;\n";
    h += "#define getFile(name) (name)\n";
    h += "#define AUREA_TEXTURE_COUNT " + std::to_string(m.textures.size()) + "\n";
    h += "layout(set = 0, binding = 12, std140) uniform AureaPluginBlock {\n"
         "    vec4 resolution;   // xy = texels deste passe, zw = 1/xy\n"
         "    vec4 time;         // x = segundos, y = quadro, z = fps\n"
         "    vec4 layer;        // xy = tamanho da camada (px), zw = texels por px da camada neste passe\n"
         "    vec4 region;       // xy = origem da regiao (px da camada), zw = tamanho (px da camada)\n";
    if (!m.textureParameters)
        h += "    vec4 params[" + std::to_string(param_slots(m)) + "];   // um vec4 por parametro, na ordem de plugin.json\n";
    if (m.scene3d) {
        h += "    mat4 view;          // vista <- mundo (x direita, y baixo, z frente)\n"
             "    mat4 compFromWorld; // px da composicao (homogeneo) <- mundo\n"
             "    mat4 compFromLayer; // px da composicao (homogeneo) <- px da camada\n"
             "    vec4 camera;        // xyz posicao no mundo, w = 1 camera de camada\n"
             "    vec4 lens;          // x fovY (rad), y plano proximo, z aspecto, w focal (px)\n"
             "    vec4 comp;          // xy tamanho da composicao (px), zw = 1/xy\n"
             "    mat4 layerWorld[" + std::to_string(kMaxLayerParams) + "]; // mundo <- px de cada camada ligada\n"
             "    vec4 layerPos[" + std::to_string(kMaxLayerParams) + "];   // xyz ancora no mundo, w = 1 ligada\n"
             "    vec4 layerInfo[" + std::to_string(kMaxLayerParams) + "];  // x tipo (6 nulo, 8 camera, 9 luz), y fovY, z 3D\n";
    }
    if (sceneDepth) h += "    mat4 aurea_depthWorldFromClip;\n    vec4 aurea_depthCamera;\n";
    h += "} aurea;\n";
    if (m.compute.enabled()) h += compute_buffers_glsl(m, nullptr, computeAvailable);
    // Parameter names belong to the author's shader. Keep opted-in shaders'
    // defines out of engine helpers and preserve the cached headers of old plugins.
    std::string userDefines;
    std::string& defines = sceneDepth || m.compute.enabled() ? userDefines : h;
    u32 layerSlot = 0;
    u32 slot = 0;
    for (u32 i = 0; i < m.params.size(); ++i) {
        // "layer": o nome vira a POSIÇÃO da camada ligada (aurea_layer_*(nome)).
        const ParamDecl& d = m.params[i];
        if (d.kind == ParamKind::Layer) defines += "#define " + d.id + " " + std::to_string(layerSlot++) + "\n";
        else if (d.kind == ParamKind::Curve) defines += "#define " + d.id + "(t) aurea_curve_at(" + std::to_string(slot) + ", t)\n";
        else if (d.kind == ParamKind::Gradient) defines += "#define " + d.id + "(t) aurea_gradient_at(" + std::to_string(slot) + ", t)\n";
        else if (d.kind == ParamKind::LayerImage) defines += "#define " + d.id + "_connected (" + param_ref(m, slot) + ".x > 0.5)\n";
        else defines += "#define " + d.id + " " + param_macro(d, param_ref(m, slot)) + "\n";
        slot += param_slot_size(d);
    }
    if (m.audio) {
        const std::string audio = param_ref(m, slot);
        h += "#define AUREA_AUDIO_PEAK (" + audio + ".x)\n";
        if (m.v31) {
            h += "#define AUREA_AUDIO_VALID (" + audio + ".y > 0.5)\n"
                 "#define aurea_audio(band) (AUREA_AUDIO_VALID ? texture(aurea_audio_spectrum, vec2((band), 0.5)).r : 0.0)\n";
        } else {
            h += "#define aurea_audio(band) (texture(aurea_audio_spectrum, vec2((band), 0.5)).r)\n";
        }
    }
    if (m.scene3d) h += "#define AUREA_SCENE3D 1\n";
    if (m.compute.enabled()) h += simulation_fragment_helpers();
    else h += kHelpers;
    if (m.scene3d) h += kHelpers3D;
    if (sceneDepth) {
        h += "#define AUREA_DEPTH_VALID (aurea_depth_valid())\n#define AUREA_DEPTH_SKY 1e20\n";
        h += kHelpersSceneDepth;
    }
    const auto uses = [&](ParamKind k) { return std::any_of(m.params.begin(), m.params.end(), [&](const ParamDecl& d) { return d.kind == k; }); };
    if (uses(ParamKind::Curve) || uses(ParamKind::Gradient)) {
        if (!m.textureParameters) h += "#define aurea_param_at(i) (aurea.params[i])\n";
        if (uses(ParamKind::Curve)) h += kHelpersCurve;
        if (uses(ParamKind::Gradient)) h += kHelpersGradient;
    }
    h += userDefines;
    return h;
}

std::string shader_footer(const Manifest& m, u32 pass) {
    const bool last = pass + 1 == m.passes.size();
    std::string f = "\n";
    if (m.sceneDepth != SceneDepthResolution::None || m.compute.enabled())
        for (const ParamDecl& param : m.params) f += "#undef " + param.id + "\n";
    f += "void main() {\n    vec4 c = aurea_main(v_uv);\n";
    // Um NaN/inf do autor não contamina a composição inteira.
    f += "    if (any(isnan(c)) || any(isinf(c))) c = vec4(0.0);\n";
    if (last && m.colorSpace == ColorSpace::Srgb) {
        // sRGB de alfa reto (o que o shader viu) → linear pré-multiplicado do motor.
        f += "    c = clamp(c, 0.0, 1.0);\n";
        f += "    c = vec4(aurea_srgb_to_linear(c.rgb) * c.a, c.a);\n";
    }
    f += "    o_color = c;\n}\n";
    return f;
}

bool compile_pass(const Manifest& m, u32 pass, std::string_view userSource, std::vector<u32>& spirv,
                  std::string& error, bool computeAvailable) {
    if (m.compute.enabled() && !check_simulation_source(userSource, false, error)) return false;
    const std::string header = shader_header(m, pass, computeAvailable);
    const std::string footer = shader_footer(m, pass);
    // O arquivo do autor termina sem quebra de linha: o main não pode colar nele.
    std::string user(userSource);
    if (user.empty() || user.back() != '\n') user += '\n';
    const runtime_shaders::SourcePart parts[] = {
        {"aurea_header", header},
        {m.passes[pass].shader, user},
        {"aurea_main", footer},
    };
    return runtime_shaders::compile_glsl(ShaderStage::Fragment, parts, spirv, error) &&
           (!m.compute.enabled() || validate_compute_spirv(spirv, error));
}

std::string compute_shader_header(const Manifest& m, u32 passIndex) {
    const ComputePassDecl& pass = m.compute.passes[passIndex];
    std::string h = "#version 450\n#define AUREA_PLUGIN 1\n";
    h += "layout(local_size_x = " + std::to_string(pass.workgroupSize) + ", local_size_y = 1, local_size_z = 1) in;\n";
    h += "layout(set = 0, binding = " + std::to_string(binding::kUniform) +
         ", std140) uniform AureaSimulation {\n    vec4 clock;\n    vec4 params[" +
         std::to_string(compute_param_slots(m)) + "];\n} aurea_sim;\n";
    h += "#define AUREA_SIM_TIME (aurea_sim.clock.x)\n"
         "#define AUREA_SIM_DT (aurea_sim.clock.y)\n"
         "#define AUREA_SIM_STEP uint(aurea_sim.clock.z)\n"
         "#define AUREA_SIM_RESET (aurea_sim.clock.w > 0.5)\n";
    h += compute_buffers_glsl(m, &pass, true);
    h += "const uint aurea_private_lanes = " + std::to_string(pass.elements) + "u;\n";
    h += "void aurea_compute(uint index);\n";
    u32 slot = 0;
    for (const ParamDecl& p : m.params) {
        if (!compute_param(p)) continue;
        h += "#define " + p.id + " " + param_macro(p, "aurea_sim.params[" + std::to_string(slot++) + "]") + "\n";
    }
    return h;
}

std::string compute_shader_footer(const Manifest& m) {
    std::string f = "\n";
    for (const ParamDecl& p : m.params)
        if (compute_param(p)) f += "#undef " + p.id + "\n";
    f += "void main() {\n    uint index = gl_GlobalInvocationID.x;\n";
    for (const ComputeBufferDecl& b : m.compute.buffers) {
        const std::string offset = std::to_string(b.offset) + "u";
        f += "    if (index < " + std::to_string(b.count) + "u) aurea_private_next[" + offset +
             " + index] = aurea_private_previous[" + offset + " + index];\n";
    }
    f += "    if (index < aurea_private_lanes) aurea_compute(index);\n}\n";
    return f;
}

bool compile_compute_pass(const Manifest& m, u32 pass, std::string_view userSource, std::vector<u32>& spirv,
                          std::string& error) {
    if (!check_simulation_source(userSource, true, error)) return false;
    const std::string header = compute_shader_header(m, pass);
    const std::string footer = compute_shader_footer(m);
    const runtime_shaders::SourcePart parts[] = {
        {"aurea_compute_header", header},
        {m.compute.passes[pass].shader, userSource},
        {"aurea_compute_main", footer},
    };
    u32 invocationCost = 0;
    if (!runtime_shaders::compile_glsl(ShaderStage::Compute, parts, spirv, error) ||
        !validate_compute_spirv(spirv, error, &invocationCost)) return false;
    // Give each pass an equal share of the frame budget. Round dispatch up
    // just like the runtime, since the padding lanes execute the engine wrapper.
    const u32 group = m.compute.passes[pass].workgroupSize;
    const u64 invocations = static_cast<u64>((m.compute.dispatchElements + group - 1) / group) * group;
    constexpr u64 kFrameInstructionBudget = 128ull << 20;
    if (invocations * invocationCost * m.compute.stepsPerFrame * m.compute.passes.size() > kFrameInstructionBudget) {
        error = "shader compute: o passe ultrapassa sua cota de trabalho por quadro";
        return false;
    }
    return true;
}

bool validate_compute_spirv(std::span<const u32> spirv, std::string& error, u32* invocationCost) {
    // SPIR-V 1.0 instruction numbers. Reject loops and recursively count call
    // sites so straight-line source cannot hide exponential GPU work.
    constexpr u32 kFunction = 54, kFunctionEnd = 56, kFunctionCall = 57;
    constexpr u32 kEntryPoint = 15, kLoopMerge = 246;
    constexpr u32 kMaxInvokedInstructions = 2048;
    struct FunctionCost {
        std::vector<u32> calls;
        u32 instructions = 0;
        u32 total = 0;
    };
    const auto fail = [&](const char* message) {
        error = message;
        return false;
    };
    if (spirv.size() < 5 || spirv.size() > 32768 || spirv[0] != 0x07230203u)
        return fail("shader compute: SPIR-V invalido ou acima de 128 KiB");
    std::unordered_map<u32, FunctionCost> functions;
    FunctionCost* current = nullptr;
    u32 entryId = 0;
    for (usize i = 5; i < spirv.size();) {
        const u32 count = spirv[i] >> 16;
        const u32 op = spirv[i] & 0xffffu;
        if (count == 0 || count > spirv.size() - i) return fail("shader compute: instrucao SPIR-V invalida");
        if (op == kLoopMerge) return fail("shader compute: lacos nao sao permitidos na simulacao");
        if (op == kEntryPoint && count >= 3) entryId = spirv[i + 2];
        if (op == kFunction && count >= 3) current = &functions[spirv[i + 2]];
        else if (op == kFunctionEnd) current = nullptr;
        else if (current) {
            ++current->instructions;
            if (op == kFunctionCall && count >= 4) current->calls.push_back(spirv[i + 3]);
        }
        i += count;
    }
    const auto cost = [&](auto&& get, u32 id, u32 depth) -> u32 {
        constexpr u32 exceeded = kMaxInvokedInstructions + 1;
        const auto f = functions.find(id);
        if (f == functions.end() || depth > 32) return exceeded;
        FunctionCost& item = f->second;
        if (item.total != 0) return item.total;
        item.total = exceeded; // re-entry would be recursion
        u32 total = item.instructions;
        for (const u32 call : item.calls) {
            total += get(get, call, depth + 1);
            if (total > kMaxInvokedInstructions) return exceeded;
        }
        return item.total = total;
    };
    const u32 total = cost(cost, entryId, 0);
    if (!entryId || total > kMaxInvokedInstructions)
        return fail("shader compute: caminho de execucao ultrapassa 2048 instrucoes por invocacao");
    if (invocationCost) *invocationCost = total;
    return true;
}

} // namespace aurea::plugins
