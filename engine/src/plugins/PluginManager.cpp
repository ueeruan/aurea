#include "aurea/plugins/PluginManager.hpp"
#include "aurea/core/Log.hpp"
#include "aurea/core/Time.hpp"
#include "aurea/project/FileIO.hpp"
#include "aurea/project/Presets.hpp"
#include "aurea/project/ProjectPackage.hpp"
#include "aurea/plugins/Script.hpp"
#include "PluginInternal.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <system_error>

#if defined(__linux__)
    #include <fcntl.h>
    #include <unistd.h>
#endif

#include "stb_image.h"   // a implementação mora em scene3d/GltfImporter.cpp

namespace aurea::hyper::neural { u64 system_available_bytes() noexcept; }   // hyper/neural/NeuralCommon.cpp

namespace aurea::plugins {

namespace fs = std::filesystem;

namespace {

std::string utf8(const fs::path& p) {
    const auto s = p.u8string();
    return std::string(s.begin(), s.end());
}

fs::path path_of(const std::string& s) {
    return fs::path(std::u8string(s.begin(), s.end()));
}

bool read_text_file(const fs::path& path, usize maxBytes, std::string& out) {
    std::vector<u8> bytes;
    if (!fileio::read_all(utf8(path), bytes, maxBytes)) return false;
    out.assign(bytes.begin(), bytes.end());
    return true;
}

/// Caminho de arquivo DENTRO do pacote: relativo, sem "..", sem unidade.
bool safe_relative(std::string_view name) {
    if (name.empty() || name.size() > 128) return false;
    if (name.front() == '/' || name.front() == '\\' || name.find(':') != std::string_view::npos) return false;
    usize start = 0;
    while (start <= name.size()) {
        usize end = name.find_first_of("/\\", start);
        if (end == std::string_view::npos) end = name.size();
        const std::string_view part = name.substr(start, end - start);
        if (part.empty() || part == "." || part == "..") return false;
        start = end + 1;
    }
    return true;
}

/// Um plugin pronto para registrar: lido, conferido e compilado (CPU).
struct Prepared {
    Manifest manifest;
    struct Shader {
        ShaderStage stage = ShaderStage::Fragment;
        std::vector<u32> spirv;
        std::string file;
        bool usesCompute = false;
    };
    std::vector<Shader> spirv;
    std::vector<CompiledStackStep> stack;
    PluginImages images;   ///< 0.4.6: as "textures" decodificadas, na ordem do manifesto
    std::string frameSource;   ///< formato 3: o texto do frameScript
    std::shared_ptr<const AudioProgram> audioProgram;
};

u64 fnv64(const void* data, usize n, u64 h = 1469598103934665603ull) noexcept {
    const auto* p = static_cast<const u8*>(data);
    for (usize i = 0; i < n; ++i) { h ^= p[i]; h *= 1099511628211ull; }
    return h;
}

/// 0.4.6 (otimização): o SPIR-V de cada passe fica em <plugin>/.cache, pela
/// impressão do texto EXATO que o glslang compilaria (cabeçalho do motor +
/// arquivo do autor + main). Abrir o app não recompila mais todos os plugins;
/// motor novo (cabeçalho mudou) ou shader editado = outra chave, recompila.
bool compile_pass_cached(const fs::path& root, const Manifest& m, u32 pass, std::string_view source,
                         std::vector<u32>& spirv, std::string& error) {
    const std::string header = shader_header(m, pass);
    const std::string footer = shader_footer(m, pass);
    u64 key = fnv64("aurea-plugin-spv-1", 18);
    key = fnv64(header.data(), header.size(), key);
    key = fnv64(source.data(), source.size(), key);
    key = fnv64(footer.data(), footer.size(), key);
    char name[64];
    std::snprintf(name, sizeof(name), "passe%u-%016llx.spv", pass, static_cast<unsigned long long>(key));
    const fs::path file = root / ".cache" / name;
    std::vector<u8> bytes;
    if (fileio::read_all(utf8(file), bytes, 64u << 20) && bytes.size() >= 20 && bytes.size() % 4 == 0) {
        spirv.resize(bytes.size() / 4);
        std::memcpy(spirv.data(), bytes.data(), bytes.size());
        if (spirv[0] == 0x07230203u) return true;
        spirv.clear();
    }
    if (!compile_pass(m, pass, source, spirv, error)) return false;
    std::error_code ec;
    fs::create_directories(root / ".cache", ec);
    if (!ec) (void)fileio::write_atomic(utf8(file), spirv.data(), spirv.size() * 4);
    return true;
}

struct Failure {
    Errc code = Errc::InvalidArgument;
    std::string errorCode;
    std::string message;
};

bool prepare(const fs::path& root, const EffectRegistry& registry, Prepared& out, Failure& fail) {
    std::string text;
    if (!read_text_file(root / "plugin.json", kMaxManifestBytes + 4, text)) {
        fail = {Errc::UnsupportedFormat, "manifest", "plugin.json ausente ou ilegivel no pacote"};
        return false;
    }
    std::string error;
    if (!parse_manifest(text, out.manifest, error)) {
        fail = {Errc::InvalidArgument, "manifest", error};
        return false;
    }
    const Manifest& m = out.manifest;
    if (m.kind == Kind::Shader) {
        if (!runtime_shaders::compiler_available()) {
            fail = {Errc::NotSupported, "unsupported", "este build do app nao compila shaders de plugin"};
            return false;
        }
        auto read_shader = [&](const std::string& file, std::string& source) {
            if (!safe_relative(file)) {
                fail = {Errc::InvalidArgument, "manifest", "caminho de shader invalido: " + file};
                return false;
            }
            const fs::path path = root / path_of(file);
            std::error_code ec;
            if (!fs::is_regular_file(path, ec)) {
                fail = {Errc::NotFound, "shader_source", "arquivo de shader ausente: " + file};
                return false;
            }
            const auto size = fs::file_size(path, ec);
            if (ec || size > kMaxShaderBytes) {
                fail = {Errc::BudgetExceeded, "shader_source", file + " maior que 1 MB"};
                return false;
            }
            if (!read_text_file(path, kMaxShaderBytes, source)) {
                fail = {Errc::IoError, "shader_source", "nao foi possivel ler " + file};
                return false;
            }
            return true;
        };
        for (u32 p = 0; p < m.passes.size(); ++p) {
            const auto& file = m.passes[p].shader;
            std::string source;
            if (!read_shader(file, source)) return false;
            Prepared::Shader normal{ShaderStage::Fragment, {}, file, m.compute.enabled()};
            const bool compiled = m.compute.enabled()
                ? compile_pass(m, p, source, normal.spirv, error, true)
                : compile_pass_cached(root, m, p, source, normal.spirv, error);
            if (!compiled) {
                fail = {Errc::ShaderCompileFailed, "shader_compile", file + ": " + error};
                return false;
            }
            out.spirv.push_back(std::move(normal));
            if (m.compute.enabled()) {
                Prepared::Shader fallback{ShaderStage::Fragment, {}, file, false};
                if (!compile_pass(m, p, source, fallback.spirv, error, false)) {
                    fail = {Errc::ShaderCompileFailed, "shader_fallback", file + ": " + error};
                    return false;
                }
                out.spirv.push_back(std::move(fallback));
            }
        }
        for (u32 p = 0; p < m.compute.passes.size(); ++p) {
            const auto& file = m.compute.passes[p].shader;
            std::string source;
            if (!read_shader(file, source)) return false;
            Prepared::Shader shader{ShaderStage::Compute, {}, file, true};
            if (!compile_compute_pass(m, p, source, shader.spirv, error)) {
                fail = {Errc::ShaderCompileFailed, "shader_compute", file + ": " + error};
                return false;
            }
            out.spirv.push_back(std::move(shader));
        }
        // 0.4.6: "textures" (o getFile do GLSL): cada imagem do pacote existe,
        // cabe e decodifica — na instalação e a cada abertura (fica na RAM).
        for (const TextureDecl& t : m.textures) {
            if (!safe_relative(t.file)) {
                fail = {Errc::InvalidArgument, "manifest", "textura \"" + t.name + "\": caminho invalido \"" + t.file + "\""};
                return false;
            }
            auto img = std::make_shared<PluginImage>();
            if (!decode_plugin_image(utf8(root / path_of(t.file)), m.id, t, m.colorSpace == ColorSpace::Srgb, *img, error)) {
                fail = {Errc::InvalidArgument, "texture", "textura \"" + t.name + "\": " + error};
                return false;
            }
            out.images.push_back(std::move(img));
        }
    } else if (m.kind == Kind::Audio) {
        auto program = prepare_audio_program(m.audioGraph, utf8(root));
        if (!program.ok()) {
            fail = {program.code(), "audio", "audio graph or impulse exceeds its admission limits"};
            return false;
        }
        out.audioProgram = std::move(*program);
    } else if (m.kind == Kind::Stack) {
        if (!compile_stack(m, registry, out.stack, error)) {
            fail = {Errc::InvalidArgument, "stack", error};
            return false;
        }
    }
    // 0.3.4 plugins: o script existe, cabe e compila (só a sintaxe: nada roda
    // na instalação); as imagens dos painéis existem e cabem.
    if (!m.script.empty()) {
        const fs::path path = root / path_of(m.script);
        std::error_code ec;
        if (!fs::is_regular_file(path, ec)) {
            fail = {Errc::NotFound, "script", "arquivo de script ausente: " + m.script};
            return false;
        }
        const auto size = fs::file_size(path, ec);
        if (ec || size > kMaxScriptBytes) {
            fail = {Errc::BudgetExceeded, "script", m.script + " maior que 8 MB"};
            return false;
        }
        std::string source;
        if (!read_text_file(path, kMaxScriptBytes, source)) {
            fail = {Errc::IoError, "script", "nao foi possivel ler " + m.script};
            return false;
        }
        script::ScriptError se;
        if (!script::check_syntax(source, m.script, se)) {
            fail = {Errc::InvalidArgument, "script", se.text()};
            return false;
        }
    }
    if (!m.frameScript.empty()) {
        std::string source;
        if (!read_text_file(root / path_of(m.frameScript), kMaxScriptBytes, source)) {
            fail = {Errc::NotFound, "script", "arquivo de script ausente: " + m.frameScript};
            return false;
        }
        script::ScriptError se;
        if (!script::check_syntax(source, m.frameScript, se)) {
            fail = {Errc::InvalidArgument, "script", se.text()};
            return false;
        }
        out.frameSource = std::move(source);
    }
    bool imagesOk = true;
    for (const PanelDecl& panel : m.ui.panels) {
        for_each_control(panel.controls, [&](const ControlDecl& c) {
            if (c.src.empty() || !imagesOk) return;
            std::error_code ec;
            const fs::path path = root / path_of(c.src);
            if (!fs::is_regular_file(path, ec)) {
                fail = {Errc::NotFound, "ui", "imagem do controle \"" + c.id + "\" ausente: " + c.src};
                imagesOk = false;
            } else if (fs::file_size(path, ec) > kMaxImageBytes || ec) {
                fail = {Errc::BudgetExceeded, "ui", "imagem " + c.src + " maior que 32 MB"};
                imagesOk = false;
            }
        });
    }
    return imagesOk;
}

PluginInfo info_of(const Manifest& m, const fs::path& dir) {
    PluginInfo i;
    i.id = m.id;
    i.version = m.version;
    i.author = m.author;
    i.kind = m.kind;
    i.scene3d = m.scene3d;
    i.category = m.category;
    i.names = m.name;
    i.descriptions = m.description;
    i.effectKey = effect_key(m.id);
    i.effectTypeId = effect_type_id(i.effectKey);
    i.directory = utf8(dir);
    i.params = m.params;
    i.passCount = static_cast<u32>(m.passes.size());
    // 0.3.4 plugins
    i.format = m.format;
    i.script = m.script;
    i.permissions = m.permissions;
    i.ui = m.ui;
    i.strings = m.strings;
    return i;
}

/// O efeito do plugin (os ids de shader já registrados, se for "shader").
std::unique_ptr<Effect> make_effect(const Prepared& p, const std::vector<ShaderId>& shaders) {
    if (p.manifest.kind == Kind::Shader) return make_shader_effect(p.manifest, shaders, p.images, p.frameSource);
    if (p.manifest.kind == Kind::Audio) return make_audio_effect(p.manifest, p.audioProgram);
    return make_stack_effect(p.manifest, p.stack);
}

std::vector<ShaderId> register_shaders(const Prepared& p) {
    std::vector<ShaderId> ids;
    for (usize k = 0; k < p.spirv.size(); ++k) {
        const auto& shader = p.spirv[k];
        const ShaderId id = runtime_shaders::register_shader(
            shader.stage, shader.spirv, "plugin " + p.manifest.id + ": " + shader.file);
        if (id == ShaderId::Count) {
            for (const ShaderId done : ids) runtime_shaders::unregister_shader(done);
            return {};
        }
        ids.push_back(id);
    }
    return ids;
}

std::string package_error(Errc code) {
    switch (code) {
        case Errc::UnsupportedFormat: return "o arquivo nao e um pacote .aureaplugin (um ZIP com plugin.json)";
        case Errc::CorruptData: return "pacote corrompido (ZIP invalido, nome de arquivo inseguro ou CRC errado)";
        case Errc::BudgetExceeded: return "pacote grande demais";
        case Errc::IoError: return "nao foi possivel ler o pacote";
        case Errc::StorageFull: return "sem espaco para instalar o plugin";
        default: return std::string("nao foi possivel abrir o pacote: ") + std::string(to_string(code));
    }
}

void remove_tree(const fs::path& p) {
    std::error_code ec;
    fs::remove_all(p, ec);
}

/// Extrai (ZIP) ou converte (ISF) `source` em `staging`. `pluginRoot` = a pasta
/// com o plugin.json. Falso = `code`/`message` dizem o motivo.
bool unpack(const fs::path& source, const std::string& path, const fs::path& staging, fs::path& pluginRoot, Errc& code,
            std::string& message) {
    std::error_code ec;
    std::string ext = utf8(source.extension());
    std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    pluginRoot = staging;
    if (ext == ".fs" || ext == ".isf") {
        std::string text;
        if (!read_text_file(source, kMaxShaderBytes, text)) { code = Errc::BudgetExceeded; message = "ISF: arquivo ilegivel ou maior que 1 MB"; return false; }
        Manifest manifest;
        std::string shaderFile, shaderText, error;
        if (!isf_to_plugin(utf8(source.filename()), text, manifest, shaderFile, shaderText, error)) {
            code = Errc::UnsupportedFormat;
            message = error;
            return false;
        }
        fs::create_directories(staging, ec);
        if (ec) { code = Errc::IoError; message = "nao foi possivel criar a pasta temporaria"; return false; }
        const std::string json = manifest_json(manifest);
        if (!fileio::write_atomic(utf8(staging / "plugin.json"), json.data(), json.size()).ok()
            || !fileio::write_atomic(utf8(staging / path_of(shaderFile)), shaderText.data(), shaderText.size()).ok()) {
            code = Errc::IoError;
            message = "nao foi possivel gravar o plugin convertido";
            return false;
        }
        return true;
    }
    std::vector<std::string> files;
    const Status extracted = package::extract_model_archive(path, utf8(staging), files, kMaxUnpackedBytes);
    if (!extracted.ok()) { code = extracted.code(); message = package_error(extracted.code()); return false; }
    // ZIP feito da PASTA (plugin.json dentro de uma subpasta única): aceito.
    if (!fs::is_regular_file(staging / "plugin.json", ec)) {
        fs::path only;
        u32 dirs = 0;
        for (fs::directory_iterator it(staging, ec), end; !ec && it != end; it.increment(ec)) {
            std::error_code e2;
            if (it->is_directory(e2)) { only = it->path(); ++dirs; }
        }
        if (dirs == 1 && fs::is_regular_file(only / "plugin.json", ec)) pluginRoot = only;
        else { code = Errc::UnsupportedFormat; message = "plugin.json ausente no pacote"; return false; }
    }
    return true;
}

} // namespace

MemoryRoom measure_memory_room() noexcept {
    MemoryRoom room;
    if (const u64 bytes = hyper::neural::system_available_bytes()) room.availableBytes = bytes;
#if defined(__linux__)
    // O teto nem sempre é legível para o app; 65530 é o padrão do kernel.
    u64 limit = 65530;
    if (std::FILE* f = std::fopen("/proc/sys/vm/max_map_count", "r")) {
        unsigned long long v = 0;
        if (std::fscanf(f, "%llu", &v) == 1 && v > 0) limit = v;
        std::fclose(f);
    }
    if (const int fd = ::open("/proc/self/maps", O_RDONLY | O_CLOEXEC); fd >= 0) {
        char buffer[1 << 14];
        u64 used = 0;
        for (ssize_t n; (n = ::read(fd, buffer, sizeof(buffer))) > 0;) used += static_cast<u64>(std::count(buffer, buffer + n, '\n'));
        ::close(fd);
        if (used) room.freeMappings = limit > used ? limit - used : 0;
    }
#endif
    return room;
}

PluginManager::~PluginManager() { shutdown(); }

void PluginManager::set_directory(std::string directory) {
    std::lock_guard<std::mutex> lock(mutex_);
    directory_ = std::move(directory);
}

bool decode_plugin_image(const std::string& path, const std::string& pluginId, const TextureDecl& decl,
                         bool srgbPlugin, PluginImage& out, std::string& error) {
    std::vector<u8> bytes;
    std::error_code ec;
    const fs::path fp = path_of(path);
    if (!fs::is_regular_file(fp, ec)) { error = "arquivo ausente no pacote: " + decl.file; return false; }
    if (fs::file_size(fp, ec) > kMaxTextureBytes || ec) { error = decl.file + " maior que 64 MB"; return false; }
    if (!fileio::read_all(path, bytes, kMaxTextureBytes)) { error = "nao foi possivel ler " + decl.file; return false; }
    int w = 0, h = 0, comp = 0;
    if (!stbi_info_from_memory(bytes.data(), static_cast<int>(bytes.size()), &w, &h, &comp)) {
        error = decl.file + " nao e PNG/JPG valido";
        return false;
    }
    if (w <= 0 || h <= 0 || w > static_cast<int>(kMaxTextureSide) || h > static_cast<int>(kMaxTextureSide)) {
        error = decl.file + ": lado maior que " + std::to_string(kMaxTextureSide) + " px";
        return false;
    }
    stbi_uc* px = stbi_load_from_memory(bytes.data(), static_cast<int>(bytes.size()), &w, &h, &comp, 4);
    if (!px) { error = decl.file + ": " + (stbi_failure_reason() ? stbi_failure_reason() : "decodificacao falhou"); return false; }
    out.width = static_cast<u32>(w);
    out.height = static_cast<u32>(h);
    out.rgba.assign(px, px + static_cast<usize>(w) * static_cast<usize>(h) * 4);
    stbi_image_free(px);
    // Cor num plugin linear: a GPU lineariza ao amostrar (RGBA8_sRGB). Plugin
    // sRGB ou "colorSpace": "data": os bytes como estão.
    out.srgb = !decl.data && !srgbPlugin;
    u64 key = fnv64(pluginId.data(), pluginId.size());
    key = fnv64(decl.name.data(), decl.name.size(), key);
    key = fnv64(out.rgba.data(), out.rgba.size(), key);
    out.key = key ^ (out.srgb ? 0x5352474200000000ull : 0ull);
    return true;
}

std::string PluginManager::directory() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return directory_;
}

const char* PluginManager::intern(std::string message) {
    // Chamado sob mutex_. O conjunto nunca apaga: o ponteiro vale até o fim.
    return messages_.insert(std::move(message)).first->c_str();
}

void PluginManager::unregister_locked(Installed& p) noexcept {
    if (p.registered) (void)registry_.retire(p.info.effectTypeId);
    p.registered = false;
    for (const ShaderId id : p.shaders) runtime_shaders::unregister_shader(id);
    p.shaders.clear();
}

void PluginManager::shutdown() noexcept {
    std::lock_guard<std::mutex> lock(mutex_);
    for (Installed& p : plugins_) unregister_locked(p);
    plugins_.clear();
}

namespace {
constexpr const char* kBootCounter = ".sessoes";
constexpr const char* kSafeFlag = ".modo-seguro";
constexpr u32 kUncleanSessionsForSafeMode = 2;
} // namespace

u32 PluginManager::read_counter(const char* name) const noexcept {
    std::string text;
    if (directory_.empty() || !read_text_file(path_of(directory_) / name, 32, text)) return 0;
    return static_cast<u32>(std::strtoul(text.c_str(), nullptr, 10));
}

void PluginManager::write_counter(const char* name, u32 value) const noexcept {
    if (directory_.empty()) return;
    std::error_code ec;
    fs::create_directories(path_of(directory_), ec);
    const std::string text = std::to_string(value);
    (void)fileio::write_atomic(utf8(path_of(directory_) / name), text.data(), text.size());
}

void PluginManager::begin_session() noexcept {
    std::lock_guard<std::mutex> lock(mutex_);
    const u32 unclean = read_counter(kBootCounter);
    safeModeAutomatic_ = unclean >= kUncleanSessionsForSafeMode;
    safeMode_ = read_counter(kSafeFlag) != 0 || safeModeAutomatic_;
    write_counter(kBootCounter, unclean + 1);
}

void PluginManager::mark_healthy() noexcept {
    std::lock_guard<std::mutex> lock(mutex_);
    write_counter(kBootCounter, 0);
}

void PluginManager::set_safe_mode(bool on) noexcept {
    std::lock_guard<std::mutex> lock(mutex_);
    safeMode_ = on;
    safeModeAutomatic_ = false;
    write_counter(kSafeFlag, on ? 1 : 0);
    if (!on) write_counter(kBootCounter, 0);
}

bool PluginManager::safe_mode() const noexcept {
    std::lock_guard<std::mutex> lock(mutex_);
    return safeMode_;
}

bool PluginManager::safe_mode_automatic() const noexcept {
    std::lock_guard<std::mutex> lock(mutex_);
    return safeModeAutomatic_;
}

u32 PluginManager::load_all() noexcept {
    std::lock_guard<std::mutex> lock(mutex_);
    for (Installed& p : plugins_) unregister_locked(p);
    plugins_.clear();
    if (directory_.empty()) return 0;
    load_state_locked();   // 0.3.4 plugins: ligado/desligado e permissões
    const fs::path root = path_of(directory_);
    std::error_code ec;
    if (!fs::is_directory(root, ec)) return 0;
    std::vector<fs::path> dirs;
    for (fs::directory_iterator it(root, ec), end; !ec && it != end; it.increment(ec)) {
        std::error_code e2;
        if (!it->is_directory(e2)) continue;
        const std::string name = utf8(it->path().filename());
        if (name.empty()) continue;
        if (name.front() == '.') {
            // Instalação interrompida (app fechado no meio): nada dela vale.
            if (name.starts_with(".instalando-")) remove_tree(it->path());
            continue;
        }
        dirs.push_back(it->path());
    }
    std::sort(dirs.begin(), dirs.end());
    u32 loaded = 0;
    for (const fs::path& dir : dirs) {
        if (safeMode_) {
            // Modo seguro: nada compila nem registra. A lista continua dizendo o que há.
            Installed entry;
            entry.info.id = utf8(dir.filename());
            entry.info.directory = utf8(dir);
            std::string text, why;
            Manifest manifest;
            if (read_text_file(dir / "plugin.json", kMaxManifestBytes + 4, text) && parse_manifest(text, manifest, why)) entry.info = info_of(manifest, dir);
            entry.info.ok = false;
            entry.info.errorCode = "safe_mode";
            entry.info.error = "modo seguro ligado";
            apply_state_locked(entry.info);
            plugins_.push_back(std::move(entry));
            continue;
        }
        Prepared prepared;
        Failure failure;
        Installed entry;
        if (!prepare(dir, registry_, prepared, failure)) {
            entry.info.id = utf8(dir.filename());
            entry.info.directory = utf8(dir);
            entry.info.effectKey = effect_key(entry.info.id);
            entry.info.effectTypeId = effect_type_id(entry.info.effectKey);
            if (!prepared.manifest.id.empty()) entry.info = info_of(prepared.manifest, dir);
            entry.info.ok = false;
            entry.info.errorCode = failure.errorCode;
            entry.info.error = failure.message;
            apply_state_locked(entry.info);
            AUREA_LOG_WARN("plugin '%s' nao carregou: %s", entry.info.id.c_str(), failure.message.c_str());
            plugins_.push_back(std::move(entry));
            continue;
        }
        entry.info = info_of(prepared.manifest, dir);
        apply_state_locked(entry.info);
        const bool duplicate = std::any_of(plugins_.begin(), plugins_.end(),
                                           [&](const Installed& p) { return p.info.id == entry.info.id && (p.registered || p.info.ok); });
        if (duplicate) {
            entry.info.ok = false;
            entry.info.errorCode = "duplicate";
            entry.info.error = "outra pasta ja instalou o plugin \"" + entry.info.id + "\"";
            plugins_.push_back(std::move(entry));
            continue;
        }
        // 0.3.4 plugins: "panel" não tem efeito para registrar.
        if (prepared.manifest.kind == Kind::Panel) {
            entry.info.ok = true;
            ++loaded;
            plugins_.push_back(std::move(entry));
            continue;
        }
        entry.shaders = register_shaders(prepared);
        if (entry.shaders.size() != prepared.spirv.size()) {
            entry.info.ok = false;
            entry.info.errorCode = "shader_compile";
            entry.info.error = "sem espaco para os shaders do plugin nesta sessao";
            plugins_.push_back(std::move(entry));
            continue;
        }
        const Status added = registry_.add(make_effect(prepared, entry.shaders));
        if (!added.ok()) {
            for (const ShaderId id : entry.shaders) runtime_shaders::unregister_shader(id);
            entry.shaders.clear();
            entry.info.ok = false;
            entry.info.errorCode = "registry";
            entry.info.error = added.code() == Errc::AlreadyExists ? "a chave do efeito ja existe no catalogo"
                                                                   : "o catalogo de efeitos esta cheio";
            plugins_.push_back(std::move(entry));
            continue;
        }
        entry.registered = true;
        entry.info.ok = true;
        ++loaded;
        plugins_.push_back(std::move(entry));
    }
    if (!plugins_.empty()) AUREA_LOG_INFO("plugins: %u de %zu carregados de %s", loaded, plugins_.size(), directory_.c_str());
    return loaded;
}

Result<std::string> PluginManager::install(const std::string& path, const InstallHooks& hooks) noexcept {
    std::lock_guard<std::mutex> lock(mutex_);
    auto reject = [&](Errc code, std::string message) -> Result<std::string> {
        AUREA_LOG_WARN("plugin recusado: %s", message.c_str());
        return Status{code, intern(std::move(message))};
    };
    if (directory_.empty()) return reject(Errc::InvalidState, "pasta de plugins nao configurada");
    const fs::path source = path_of(path);
    std::error_code ec;
    if (!fs::is_regular_file(source, ec)) return reject(Errc::NotFound, "arquivo nao encontrado: " + path);
    const auto bytes = fs::file_size(source, ec);
    if (ec) return reject(Errc::IoError, "nao foi possivel ler o arquivo");
    if (bytes > kMaxPackageBytes) return reject(Errc::BudgetExceeded, "pacote maior que 512 MB");

    const fs::path root = path_of(directory_);
    fs::create_directories(root, ec);
    if (ec) return reject(Errc::IoError, "nao foi possivel criar a pasta de plugins");
    const fs::path staging = root / path_of(".instalando-" + std::to_string(monotonic_ns()) + "-" + std::to_string(++stagingCounter_));
    remove_tree(staging);
    struct Cleanup {
        fs::path dir;
        ~Cleanup() { if (!dir.empty()) remove_tree(dir); }
    } cleanup{staging};

    // ISF (.fs) ou pacote ZIP.
    fs::path pluginRoot;
    {
        Errc code = Errc::InvalidArgument;
        std::string message;
        if (!unpack(source, path, staging, pluginRoot, code, message)) return reject(code, message);
    }
    // O SPIR-V guardado é do aparelho: um pacote que trouxesse o dele em .cache
    // entregava ao driver binário que o glslang nunca viu.
    remove_tree(pluginRoot / ".cache");
    std::string shortage;
    if (hooks.memoryReady && !hooks.memoryReady(shortage)) return reject(Errc::OutOfMemory, shortage);

    Prepared prepared;
    Failure failure;
    if (!prepare(pluginRoot, registry_, prepared, failure)) return reject(failure.code, failure.message);
    const Manifest& m = prepared.manifest;

    // Mesma identidade já instalada: só versão igual ou mais nova a substitui.
    auto existing = std::find_if(plugins_.begin(), plugins_.end(), [&](const Installed& p) { return p.info.id == m.id; });
    if (existing != plugins_.end() && existing->info.ok && compare_versions(m.version, existing->info.version) < 0)
        return reject(Errc::AlreadyExists, "ja esta instalada a versao " + existing->info.version + " de \"" + m.id
                                           + "\", mais nova que " + m.version);
    // 1.1.5: sem lugar no catálogo a recusa vem ANTES de mexer na pasta. Antes o
    // pacote entrava na pasta, o registro recusava e o plugin ficava "instalado"
    // (a folha dizia "já instalado") sem aparecer no catálogo nem na busca.
    const bool replacesRegistered = existing != plugins_.end() && existing->registered;
    if (m.kind != Kind::Panel && !replacesRegistered && !registry_.has_room_for(effect_type_id(effect_key(m.id))))
        return reject(Errc::BudgetExceeded, "o catalogo de efeitos esta cheio: remova plugins que nao usa");

    // O backend ativo compila cada passe (tradução para ESSL/MSL + driver).
    if (hooks.compileOnBackend) {
        const bool compute = !hooks.supportsCompute || hooks.supportsCompute(m.compute);
        for (const auto& pass : prepared.spirv) {
            if (pass.usesCompute && !compute) continue;
            runtime_shaders::Source s;
            s.stage = pass.stage;
            s.spirv = pass.spirv;
            s.name = "plugin " + m.id + ": " + pass.file;
            const std::string error = hooks.compileOnBackend(s);
            if (!error.empty())
                return reject(Errc::ShaderCompileFailed, pass.file + ": a GPU recusou o shader: " + error);
        }
    }

    std::vector<ShaderId> shaders = register_shaders(prepared);
    if (shaders.size() != prepared.spirv.size()) return reject(Errc::BudgetExceeded, "sem espaco para os shaders do plugin nesta sessao");
    auto dropShaders = [&] { for (const ShaderId id : shaders) runtime_shaders::unregister_shader(id); };

    // Quadro de teste: o efeito sozinho, com os padrões, em 256x256.
    f32 testMs = -1.0f;
    if (m.kind == Kind::Audio) {
        AudioProcessor processor;
        const auto status = processor.prepare(prepared.audioProgram);
        if (!status.ok()) { dropShaders(); return reject(status.code(), "audio state admission failed"); }
        std::vector<f32> input(kAudioMaxBlockFrames * kAudioChannels, .01f), output(input.size());
        u32 warmFrames = 0;
        for (const auto& impulse : prepared.audioProgram->impulses) warmFrames = std::max(warmFrames, impulse->frames);
        for (u32 frame = 0; frame < warmFrames; frame += kAudioMaxBlockFrames) {
            const auto warmed = processor.process_block(input.data(), output.data(), kAudioMaxBlockFrames,
                kAudioSampleRate, kAudioChannels, prepared.audioProgram->graph->defaults);
            if (!warmed.ok()) { dropShaders(); return reject(warmed.code(), "audio graph warmup failed"); }
        }
        u64 elapsed = 0;
        for (u32 block = 0; block < 8; ++block) {
            const u64 start = monotonic_ns();
            const auto processed = processor.process_block(input.data(), output.data(), kAudioMaxBlockFrames,
                kAudioSampleRate, kAudioChannels, prepared.audioProgram->graph->defaults);
            elapsed += monotonic_ns() - start;
            if (!processed.ok()) { dropShaders(); return reject(processed.code(), "audio graph failed its PCM admission test"); }
        }
        testMs = static_cast<f32>(elapsed / 8e6);
        constexpr f32 budgetMs = 1000.f * kAudioMaxBlockFrames / kAudioSampleRate * .5f;
        if (testMs > budgetMs) { dropShaders(); return reject(Errc::BudgetExceeded, "audio CPU admission exceeds 50 percent of real time"); }
    }
    if (hooks.testRender && m.kind != Kind::Panel && m.kind != Kind::Audio) {
        EffectRegistry probe;
        if (!probe.add(make_effect(prepared, shaders)).ok()) { dropShaders(); return reject(Errc::InvalidState, "efeito de teste nao registrou"); }
        if (hooks.memoryReady && !hooks.memoryReady(shortage)) { dropShaders(); return reject(Errc::OutOfMemory, shortage); }
        std::string error;
        if (!hooks.testRender(probe, effect_type_id(effect_key(m.id)), testMs, error)) {
            dropShaders();
            return reject(Errc::PipelineCompileFailed, "o quadro de teste falhou: " + error);
        }
        if (testMs > kTestRenderBudgetMs) {
            dropShaders();
            char buf[160];
            std::snprintf(buf, sizeof(buf), "o quadro de teste levou %.0f ms (limite %.0f ms em %ux%u): "
                          "simplifique o shader (lacos, amostras por pixel, passes)",
                          static_cast<double>(testMs), static_cast<double>(kTestRenderBudgetMs), kTestRenderSize, kTestRenderSize);
            return reject(Errc::Timeout, buf);
        }
    }

    // Toma o lugar da versão anterior.
    // A pasta dela sai do caminho mas só é apagada com a nova no lugar: antes, se a
    // troca falhasse, a pessoa ficava sem nenhuma das duas.
    const fs::path final = root / path_of(m.id);
    Cleanup previous{root / path_of(utf8(staging.filename()) + "-anterior")};
    if (fs::exists(final, ec)) {
        fs::rename(final, previous.dir, ec);
        if (ec) {
            dropShaders();
            return reject(Errc::IoError, "nao foi possivel trocar a versao instalada do plugin");
        }
    }
    fs::rename(pluginRoot, final, ec);
    if (ec) {
        std::error_code back;
        if (fs::exists(previous.dir, back)) fs::rename(previous.dir, final, back);
        dropShaders();
        return reject(Errc::IoError, "nao foi possivel mover o plugin para a pasta final");
    }
    if (existing != plugins_.end()) {
        unregister_locked(*existing);
        plugins_.erase(existing);
    }
    Installed entry;
    entry.info = info_of(m, final);
    entry.info.testRenderMs = testMs;
    entry.shaders = std::move(shaders);
    // 0.3.4 plugins: instalação nova = ligado e sem permissão concedida (a folha
    // de consentimento grava o que a pessoa aceitar logo depois).
    std::erase_if(state_, [&](const auto& row) { return row.first == m.id; });
    state_.emplace_back(m.id, SavedState{});
    save_state_locked();
    apply_state_locked(entry.info);
    if (m.kind == Kind::Panel) {
        entry.info.ok = true;
        AUREA_LOG_INFO("plugin instalado: %s %s (panel)", m.id.c_str(), m.version.c_str());
        plugins_.push_back(std::move(entry));
        return m.id;
    }
    const Status added = registry_.add(make_effect(prepared, entry.shaders));
    if (!added.ok()) {
        for (const ShaderId id : entry.shaders) runtime_shaders::unregister_shader(id);
        entry.shaders.clear();
        entry.info.ok = false;
        entry.info.errorCode = "registry";
        entry.info.error = "o catalogo de efeitos recusou o plugin";
        plugins_.push_back(std::move(entry));
        return reject(Errc::AlreadyExists, "o catalogo de efeitos recusou o plugin");
    }
    entry.registered = true;
    entry.info.ok = true;
    AUREA_LOG_INFO("plugin instalado: %s %s (%s, %zu passe(s), teste %.1f ms)", m.id.c_str(), m.version.c_str(),
                   kind_name(m.kind), m.passes.size(), static_cast<double>(testMs));
    plugins_.push_back(std::move(entry));
    return m.id;
}

Result<f32> PluginManager::check_draft(const std::string& folder, const InstallHooks& hooks) noexcept {
    std::lock_guard<std::mutex> lock(mutex_);
    auto reject = [&](Errc code, std::string message) -> Result<f32> {
        return Status{code, intern(std::move(message))};
    };
    const fs::path root = path_of(folder);
    std::error_code ec;
    if (folder.empty() || !fs::is_directory(root, ec)) return reject(Errc::NotFound, "pasta do rascunho nao encontrada");
    // O cache de SPIR-V do rascunho não acumula uma entrada por edição.
    struct DropCache {
        fs::path dir;
        ~DropCache() { remove_tree(dir); }
    } dropCache{root / ".cache"};
    std::string shortage;
    if (hooks.memoryReady && !hooks.memoryReady(shortage)) return reject(Errc::OutOfMemory, shortage);

    Prepared prepared;
    Failure failure;
    if (!prepare(root, registry_, prepared, failure)) return reject(failure.code, failure.message);
    const Manifest& m = prepared.manifest;
    if (m.kind == Kind::Panel || m.kind == Kind::Audio) return -1.0f;
    if (hooks.compileOnBackend) {
        const bool compute = !hooks.supportsCompute || hooks.supportsCompute(m.compute);
        for (const auto& pass : prepared.spirv) {
            if (pass.usesCompute && !compute) continue;
            runtime_shaders::Source s;
            s.stage = pass.stage;
            s.spirv = pass.spirv;
            s.name = "rascunho " + m.id + ": " + pass.file;
            const std::string error = hooks.compileOnBackend(s);
            if (!error.empty()) return reject(Errc::ShaderCompileFailed, pass.file + ": a GPU recusou o shader: " + error);
        }
    }
    std::vector<ShaderId> shaders = register_shaders(prepared);
    if (shaders.size() != prepared.spirv.size()) return reject(Errc::BudgetExceeded, "sem espaco para os shaders do plugin nesta sessao");
    struct DropShaders {
        std::vector<ShaderId>& ids;
        ~DropShaders() { for (const ShaderId id : ids) runtime_shaders::unregister_shader(id); }
    } dropShaders{shaders};
    f32 testMs = -1.0f;
    if (hooks.testRender) {
        EffectRegistry probe;
        if (!probe.add(make_effect(prepared, shaders)).ok()) return reject(Errc::InvalidState, "efeito de teste nao registrou");
        if (hooks.memoryReady && !hooks.memoryReady(shortage)) return reject(Errc::OutOfMemory, shortage);
        std::string error;
        if (!hooks.testRender(probe, effect_type_id(effect_key(m.id)), testMs, error))
            return reject(Errc::PipelineCompileFailed, "o quadro de teste falhou: " + error);
        if (testMs > kTestRenderBudgetMs) {
            char buf[160];
            std::snprintf(buf, sizeof(buf), "o quadro de teste levou %.0f ms (limite %.0f ms em %ux%u): "
                          "simplifique o shader (lacos, amostras por pixel, passes)",
                          static_cast<double>(testMs), static_cast<double>(kTestRenderBudgetMs), kTestRenderSize, kTestRenderSize);
            return reject(Errc::Timeout, buf);
        }
    }
    return testMs;
}

bool PluginManager::remove(std::string_view id) noexcept {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = std::find_if(plugins_.begin(), plugins_.end(), [&](const Installed& p) { return p.info.id == id; });
    if (it == plugins_.end()) return false;
    unregister_locked(*it);
    // 0.3.4 plugins: o estado e os dados do plugin saem junto.
    {
        const std::string pid(id);
        std::erase_if(state_, [&](const auto& row) { return row.first == pid; });
        save_state_locked();
        if (!directory_.empty() && valid_plugin_id(pid)) {
            const fs::path data = path_of(directory_) / ".dados";
            std::error_code ec;
            fs::remove(data / path_of(pid + ".json"), ec);
            remove_tree(data / path_of(pid));
        }
    }
    if (!it->info.directory.empty()) {
        // Só apaga dentro da pasta de plugins.
        const fs::path dir = path_of(it->info.directory);
        const fs::path root = path_of(directory_);
        std::error_code ec;
        const fs::path rel = fs::relative(dir, root, ec);
        if (!ec && !rel.empty() && utf8(rel).find("..") == std::string::npos) remove_tree(dir);
    }
    plugins_.erase(it);
    return true;
}

std::vector<PluginInfo> PluginManager::list() const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<PluginInfo> out;
    out.reserve(plugins_.size());
    for (const Installed& p : plugins_) out.push_back(p.info);
    std::sort(out.begin(), out.end(), [](const PluginInfo& a, const PluginInfo& b) { return a.id < b.id; });
    return out;
}

// =============================================================================
// 0.3.4 plugins: estado (ligado/permissões), consulta e inspeção
// =============================================================================
void PluginManager::load_state_locked() {
    state_.clear();
    if (directory_.empty()) return;
    std::string text;
    if (!read_text_file(path_of(directory_) / ".estado.json", 256 * 1024, text)) return;
    json::Value root;
    if (!json::parse(text, root) || !root.is_object()) return;
    for (const auto& [id, row] : root.object) {
        if (!row.is_object() || !valid_plugin_id(id)) continue;
        SavedState st;
        if (const json::Value* e = row.get("enabled"); e && e->type == json::Value::Type::Bool) st.enabled = e->boolean;
        if (const json::Value* g = row.get("granted"); g && g->is_number()) st.granted = static_cast<u32>(g->number) & 7u;
        state_.emplace_back(id, st);
    }
}

void PluginManager::save_state_locked() noexcept {
    if (directory_.empty()) return;
    json::Writer w;
    w.begin_object();
    for (const auto& [id, st] : state_) {
        w.key(id).begin_object();
        w.key("enabled").value(st.enabled);
        w.key("granted").value(st.granted);
        w.end_object();
    }
    w.end_object();
    std::error_code ec;
    fs::create_directories(path_of(directory_), ec);
    (void)fileio::write_atomic(utf8(path_of(directory_) / ".estado.json"), w.str().data(), w.str().size());
}

void PluginManager::apply_state_locked(PluginInfo& info) {
    info.generation = ++generation_;
    info.enabled = true;
    info.granted = 0;
    for (const auto& [id, st] : state_) {
        if (id != info.id) continue;
        info.enabled = st.enabled;
        info.granted = st.granted & info.permissions.mask();
    }
}

bool PluginManager::set_enabled(std::string_view id, bool on) noexcept {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = std::find_if(plugins_.begin(), plugins_.end(), [&](const Installed& p) { return p.info.id == id; });
    if (it == plugins_.end()) return false;
    it->info.enabled = on;
    auto row = std::find_if(state_.begin(), state_.end(), [&](const auto& r) { return r.first == id; });
    if (row == state_.end()) {
        state_.emplace_back(std::string(id), SavedState{});
        row = state_.end() - 1;
    }
    row->second.enabled = on;
    save_state_locked();
    return true;
}

bool PluginManager::set_granted(std::string_view id, u32 mask) noexcept {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = std::find_if(plugins_.begin(), plugins_.end(), [&](const Installed& p) { return p.info.id == id; });
    if (it == plugins_.end()) return false;
    it->info.granted = mask & it->info.permissions.mask();
    auto row = std::find_if(state_.begin(), state_.end(), [&](const auto& r) { return r.first == id; });
    if (row == state_.end()) {
        state_.emplace_back(std::string(id), SavedState{});
        row = state_.end() - 1;
    }
    row->second.granted = it->info.granted;
    save_state_locked();
    return true;
}

bool PluginManager::find(std::string_view id, PluginInfo& out) const {
    std::lock_guard<std::mutex> lock(mutex_);
    for (const Installed& p : plugins_) {
        if (p.info.id != id) continue;
        out = p.info;
        return true;
    }
    return false;
}

std::string PluginManager::data_directory() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return directory_.empty() ? std::string() : utf8(path_of(directory_) / ".dados");
}

std::string PluginManager::inspect_json(const std::string& path) noexcept {
    auto failure = [](const std::string& message) {
        json::Writer w;
        w.begin_object().key("ok").value(false).key("error").value(message).end_object();
        return w.str();
    };
    std::string root;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        root = directory_;
    }
    const fs::path source = path_of(path);
    std::error_code ec;
    if (!fs::is_regular_file(source, ec)) return failure("arquivo nao encontrado");
    if (fs::file_size(source, ec) > kMaxPackageBytes) return failure("pacote maior que 512 MB");
    const fs::path base = root.empty() ? fs::temp_directory_path(ec) : path_of(root);
    fs::create_directories(base, ec);
    const fs::path staging = base / path_of(".lendo-" + std::to_string(monotonic_ns()));
    struct Cleanup {
        fs::path dir;
        ~Cleanup() { if (!dir.empty()) remove_tree(dir); }
    } cleanup{staging};
    fs::path pluginRoot;
    Errc code = Errc::InvalidArgument;
    std::string message;
    if (!unpack(source, path, staging, pluginRoot, code, message)) return failure(message);
    std::string text;
    if (!read_text_file(pluginRoot / "plugin.json", kMaxManifestBytes + 4, text)) return failure("plugin.json ausente ou ilegivel no pacote");
    Manifest m;
    std::string error;
    if (!parse_manifest(text, m, error)) return failure(error);
    std::string installedVersion;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        for (const Installed& p : plugins_) if (p.info.id == m.id) installedVersion = p.info.version;
    }
    json::Writer w;
    w.begin_object();
    w.key("ok").value(true);
    w.key("id").value(m.id);
    w.key("version").value(m.version);
    w.key("author").value(m.author);
    w.key("kind").value(m.scene3d ? "shader3d" : kind_name(m.kind));
    w.key("format").value(m.format);
    w.key("name").begin_object();
    for (const auto& [lang, t] : m.name) w.key(lang).value(t);
    w.end_object();
    w.key("description").begin_object();
    for (const auto& [lang, t] : m.description) w.key(lang).value(t);
    w.end_object();
    w.key("hasScript").value(!m.script.empty());
    w.key("panels").value(static_cast<u32>(m.ui.panels.size()));
    w.key("actions").value(static_cast<u32>(m.ui.actions.size()));
    w.key("permissions").begin_object();
    w.key("network").begin_array();
    for (const std::string& d : m.permissions.network) w.value(d);
    w.end_array();
    w.key("clipboard").value(m.permissions.clipboard);
    w.key("files").value(m.permissions.files);
    w.end_object();
    w.key("installedVersion").value(installedVersion);
    w.end_object();
    return w.str();
}

} // namespace aurea::plugins
