// =============================================================================
//  Aurea / engine / EnginePluginTools.cpp
//
//  AureaMCP: o agente CRIA e INSTALA plugins (pedido de 07/12/2026). A pessoa
//  descreve a ideia; o agente manda os arquivos e o motor monta o pacote, confere,
//  compila e testa pelo mesmo caminho da instalação manual (Engine::install_plugin).
//
//  Regras, iguais nas duas plataformas:
//   · instala sem perguntar, mas SEM internet, área de transferência e arquivos:
//     essas permissões só a pessoa liga (Plugins: instalar e gerenciar). Ao
//     atualizar, o que ela já ligou continua se o plugin não pede nada a mais;
//   · o agente só troca, lê, executa e remove o que entrou por aqui. A marca é o
//     arquivo `.mcp` na pasta do plugin: reinstalar à mão troca a pasta e a tira.
//
//  Sem exceções (o motor compila sem elas no Android).
// =============================================================================
#include "EngineMcpTools.hpp"

#include "aurea/Engine.hpp"
#include "aurea/plugins/Plugin.hpp"
#include "aurea/project/FileIO.hpp"
#include "aurea/project/Presets.hpp"

#include <algorithm>
#include <filesystem>
#include <string_view>
#include <utility>
#include <vector>

namespace aurea::mcp_tools {

namespace {

namespace fs = std::filesystem;
using Files = std::vector<std::pair<std::string, std::string>>;

constexpr usize kMaxFiles = 64;
constexpr usize kMaxBytes = 1024 * 1024;
constexpr usize kReadText = 300 * 1024;
constexpr const char* kMarker = ".mcp";

std::string fail(std::string_view message) {
    json::Writer w;
    w.begin_object().key("ok").value(false).key("error").value(message).end_object();
    return w.str();
}

std::string str_arg(const json::Value& a, const char* key) {
    const json::Value* v = a.get(key);
    return v && v->is_string() ? v->string : std::string{};
}

fs::path path_of(const std::string& s) { return fs::path(std::u8string(s.begin(), s.end())); }
std::string utf8(const fs::path& p) {
    const auto s = p.u8string();
    return std::string(s.begin(), s.end());
}

/// Nome de arquivo do pacote: relativo, só letras, dígitos, "._-" e "/", sem parte oculta.
bool safe_name(std::string_view name) {
    if (name.empty() || name.size() > 120) return false;
    usize start = 0;
    while (start <= name.size()) {
        usize end = name.find('/', start);
        if (end == std::string_view::npos) end = name.size();
        const std::string_view part = name.substr(start, end - start);
        if (part.empty() || part.front() == '.') return false;
        for (const char c : part) {
            const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-';
            if (!ok) return false;
        }
        start = end + 1;
    }
    return true;
}

bool decode_base64(std::string_view in, std::string& out) {
    u32 acc = 0, bits = 0;
    bool padding = false;
    for (const char c : in) {
        if (c == '\n' || c == '\r' || c == ' ') continue;
        if (c == '=') { padding = true; continue; }
        u32 v = 0;
        if (c >= 'A' && c <= 'Z') v = static_cast<u32>(c - 'A');
        else if (c >= 'a' && c <= 'z') v = static_cast<u32>(c - 'a') + 26;
        else if (c >= '0' && c <= '9') v = static_cast<u32>(c - '0') + 52;
        else if (c == '+' || c == '-') v = 62;
        else if (c == '/' || c == '_') v = 63;
        else return false;
        if (padding) return false;
        acc = (acc << 6) | v;
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            out += static_cast<char>((acc >> bits) & 0xFF);
        }
    }
    return true;
}

// --- ZIP sem compressão (o formato que install_plugin lê) ------------------------------

u32 crc32(const std::string& data) {
    u32 c = 0xFFFFFFFFu;
    for (const char ch : data) {
        c ^= static_cast<u8>(ch);
        for (int k = 0; k < 8; ++k) c = c & 1 ? 0xEDB88320u ^ (c >> 1) : c >> 1;
    }
    return c ^ 0xFFFFFFFFu;
}

void put16(std::string& s, u32 v) { s += static_cast<char>(v & 0xFF); s += static_cast<char>((v >> 8) & 0xFF); }
void put32(std::string& s, u32 v) { put16(s, v & 0xFFFF); put16(s, v >> 16); }

std::string make_zip(const Files& files) {
    std::string zip, central;
    for (const auto& [name, data] : files) {
        const u32 offset = static_cast<u32>(zip.size()), size = static_cast<u32>(data.size()), crc = crc32(data);
        put32(zip, 0x04034b50); put16(zip, 20); put16(zip, 0); put16(zip, 0); put16(zip, 0); put16(zip, 0x21);
        put32(zip, crc); put32(zip, size); put32(zip, size); put16(zip, static_cast<u32>(name.size())); put16(zip, 0);
        zip += name;
        zip += data;
        put32(central, 0x02014b50); put16(central, 20); put16(central, 20); put16(central, 0); put16(central, 0);
        put16(central, 0); put16(central, 0x21); put32(central, crc); put32(central, size); put32(central, size);
        put16(central, static_cast<u32>(name.size())); put16(central, 0); put16(central, 0); put16(central, 0);
        put16(central, 0); put32(central, 0); put32(central, offset);
        central += name;
    }
    const u32 at = static_cast<u32>(zip.size()), count = static_cast<u32>(files.size());
    zip += central;
    put32(zip, 0x06054b50); put16(zip, 0); put16(zip, 0); put16(zip, count); put16(zip, count);
    put32(zip, static_cast<u32>(central.size())); put32(zip, at); put16(zip, 0);
    return zip;
}

// --- plugins instalados ----------------------------------------------------------------

bool find(const Engine& e, const std::string& id, plugins::PluginInfo& out) {
    for (auto& p : e.list_plugins()) {
        if (p.id != id) continue;
        out = std::move(p);
        return true;
    }
    return false;
}

bool by_agent(const plugins::PluginInfo& p) {
    std::error_code ec;
    return !p.directory.empty() && fs::is_regular_file(path_of(p.directory) / kMarker, ec);
}

constexpr const char* kNotMine = "this plugin was installed by the person, not through AureaMCP: you cannot read, change, run or remove it";

/// O que o pedido novo quer já estava no antigo? (só então a permissão ligada continua)
bool asks_no_more(const plugins::Permissions& now, const plugins::Permissions& before) {
    if ((now.clipboard && !before.clipboard) || (now.files && !before.files)) return false;
    return std::all_of(now.network.begin(), now.network.end(), [&](const std::string& d) {
        return std::find(before.network.begin(), before.network.end(), d) != before.network.end();
    });
}

void write_plugin(json::Writer& w, const plugins::PluginInfo& p) {
    w.key("id").value(p.id).key("version").value(p.version);
    w.key("name").begin_object();
    for (const auto& [lang, text] : p.names) w.key(lang).value(text);
    w.end_object();
    w.key("kind").value(p.kind == plugins::Kind::Panel ? "panel" : p.kind == plugins::Kind::Audio ? "audio"
                        : p.kind == plugins::Kind::Stack ? "stack" : p.scene3d ? "shader3d" : "shader");
    w.key("working").value(p.ok).key("enabled").value(p.enabled).key("installedByAgent").value(by_agent(p));
    if (p.kind != plugins::Kind::Panel) w.key("effectType").value(p.effectKey);
    if (!p.error.empty()) w.key("error").value(p.error);
    const u32 missing = p.permissions.mask() & ~p.granted;
    if (missing) {
        w.key("permissionsOff").begin_array();
        if (missing & plugins::kPermNetwork) w.value("network");
        if (missing & plugins::kPermClipboard) w.value("clipboard");
        if (missing & plugins::kPermFiles) w.value("files");
        w.end_array();
    }
}

std::string list_plugins(Engine& e) {
    json::Writer w;
    w.begin_object().key("ok").value(true).key("plugins").begin_array();
    for (const auto& p : e.list_plugins()) {
        w.begin_object();
        write_plugin(w, p);
        w.end_object();
    }
    w.end_array().end_object();
    return w.str();
}

bool read_files(const json::Value& args, Files& out, std::string& error) {
    const json::Value* list = args.get("files");
    if (!list || !list->is_array() || list->array.empty()) { error = "files must be a list of {path, text} (or {path, base64})"; return false; }
    if (list->array.size() > kMaxFiles) { error = "too many files (limit 64)"; return false; }
    usize total = 0;
    for (const json::Value& f : list->array) {
        const std::string name = f.is_object() ? str_arg(f, "path") : std::string{};
        if (!safe_name(name)) { error = "invalid file path \"" + name.substr(0, 120) + "\": use a relative path with letters, digits, . _ - and /"; return false; }
        if (std::any_of(out.begin(), out.end(), [&](const auto& o) { return o.first == name; })) { error = "duplicate file: " + name; return false; }
        const json::Value* text = f.get("text");
        const json::Value* base64 = f.get("base64");
        std::string data;
        if (text && text->is_string()) data = text->string;
        else if (!base64 || !base64->is_string() || !decode_base64(base64->string, data)) { error = name + ": send text or valid base64"; return false; }
        total += data.size();
        if (total > kMaxBytes) { error = "the plugin is larger than 1 MB"; return false; }
        out.emplace_back(name, std::move(data));
    }
    return true;
}

std::string install_plugin(Engine& e, const json::Value& args) {
    Files files;
    std::string error;
    if (!read_files(args, files, error)) return fail(error);
    const std::string root = e.plugin_directory();
    if (root.empty()) return fail("plugins are not available on this device");
    if (e.plugins_safe_mode()) return fail("plugins are in safe mode: the person must turn it off in Effects > Plugins: install and manage");

    // Um .fs sozinho é um shader ISF; o resto é um pacote com plugin.json.
    const bool isf = files.size() == 1 && files[0].first.ends_with(".fs") && files[0].first.find('/') == std::string::npos;
    if (!isf && std::none_of(files.begin(), files.end(), [](const auto& f) { return f.first == "plugin.json"; }))
        return fail("plugin.json is missing (see plugin_docs)");

    std::error_code ec;
    const fs::path dir = path_of(root) / path_of(".mcp-" + std::to_string(monotonic_ns()));
    fs::create_directories(dir, ec);
    struct Cleanup {
        fs::path dir;
        ~Cleanup() { std::error_code ignored; fs::remove_all(dir, ignored); }
    } cleanup{dir};
    const std::string package = utf8(dir / path_of(isf ? files[0].first : std::string("plugin.aureaplugin")));
    const std::string bytes = isf ? files[0].second : make_zip(files);
    if (ec || !fileio::write_atomic(package, bytes.data(), bytes.size()).ok()) return fail("could not write the plugin (is the storage full?)");

    json::Value info;
    if (!json::parse(e.inspect_plugin(package.c_str()), info)) return fail("could not read the plugin");
    const std::string id = str_arg(info, "id");
    if (id.empty()) return fail(str_arg(info, "error"));
    plugins::PluginInfo before;
    const bool update = find(e, id, before);
    if (update && !by_agent(before)) return fail("a plugin with the id \"" + id + "\" was installed by the person: use another id");

    const auto installed = e.install_plugin(package.c_str());
    if (!installed.ok()) return fail(installed.status().detail().empty() ? installed.status().message() : installed.status().detail());
    plugins::PluginInfo now;
    if (!find(e, *installed, now)) return fail("the plugin did not stay installed");
    (void)fileio::write_atomic(utf8(path_of(now.directory) / kMarker), "1", 1);
    // A instalação zera as permissões; as que a pessoa já tinha ligado voltam se nada foi pedido a mais.
    if (update && before.granted && asks_no_more(now.permissions, before.permissions)) {
        (void)e.set_plugin_permissions(now.id.c_str(), before.granted);
        (void)find(e, *installed, now);
    }
    json::Writer w;
    w.begin_object().key("ok").value(true).key("installed").value(true).key("updated").value(update);
    write_plugin(w, now);
    if (now.testRenderMs >= 0) w.key("testFrameMs").value(static_cast<f64>(now.testRenderMs));
    if (now.permissions.mask() & ~now.granted)
        w.key("tellThePerson").value("This plugin asks for permissions that only the person can turn on: Effects > Plugins: install and manage.");
    w.key("next").value(now.kind == plugins::Kind::Panel
        ? "Test it with run_plugin_function, then tell the person where the panel is."
        : "Try it: add_effect with type = effectType, then render_frame.");
    w.end_object();
    return w.str();
}

std::string get_plugin(Engine& e, const std::string& id) {
    plugins::PluginInfo p;
    if (!find(e, id, p)) return fail("no plugin with that id (see list_plugins)");
    if (!by_agent(p)) return fail(kNotMine);
    json::Writer w;
    w.begin_object().key("ok").value(true);
    write_plugin(w, p);
    w.key("files").begin_array();
    const fs::path root = path_of(p.directory);
    std::error_code ec;
    usize total = 0;
    for (fs::recursive_directory_iterator it(root, ec), end; !ec && it != end; it.increment(ec)) {
        std::error_code fileError;
        if (!it->is_regular_file(fileError)) continue;
        const std::string name = it->path().lexically_relative(root).generic_string();
        if (!safe_name(name)) continue;
        const usize size = static_cast<usize>(it->file_size(fileError));
        w.begin_object().key("path").value(name).key("bytes").value(static_cast<f64>(size));
        const bool text = name.ends_with(".json") || name.ends_with(".js") || name.ends_with(".frag") || name.ends_with(".comp") || name.ends_with(".fs");
        std::vector<u8> data;
        if (text && total + size <= kReadText && fileio::read_all(utf8(it->path()), data, kReadText)) {
            total += size;
            w.key("text").value(std::string(data.begin(), data.end()));
        }
        w.end_object();
    }
    w.end_array();
    json::Value lines;
    w.key("console").begin_array();
    if (json::parse(e.plugin_console(id.c_str()), lines) && lines.is_array()) {
        const usize from = lines.array.size() > 60 ? lines.array.size() - 60 : 0;
        for (usize i = from; i < lines.array.size(); ++i) w.value(str_arg(lines.array[i], "text").substr(0, 600));
    }
    w.end_array().end_object();
    return w.str();
}

std::string remove_plugin(Engine& e, const std::string& id) {
    plugins::PluginInfo p;
    if (!find(e, id, p)) return fail("no plugin with that id (see list_plugins)");
    if (!by_agent(p)) return fail(kNotMine);
    return e.remove_plugin(id.c_str()) ? std::string(R"({"ok":true,"removed":true})") : fail("could not remove the plugin");
}

std::string run_function(Engine& e, const std::string& id, const json::Value& args) {
    plugins::PluginInfo p;
    if (!find(e, id, p)) return fail("no plugin with that id (see list_plugins)");
    if (!by_agent(p)) return fail(kNotMine);
    const std::string function = str_arg(args, "function");
    if (function.empty() || function.size() > 64) return fail("missing function");
    const json::Value* list = args.get("args");
    if (list && !list->is_array()) return fail("args must be a list");
    std::string text = "[";
    for (usize i = 0; list && i < list->array.size(); ++i) {
        const json::Value& v = list->array[i];
        json::Writer w;
        if (v.is_string()) w.value(v.string);
        else if (v.is_number()) w.value(v.number);
        else if (v.type == json::Value::Type::Bool) w.value(v.boolean);
        else return fail("args accept text, numbers and true/false");
        text += (i ? "," : "") + w.str();
    }
    const std::string result = e.plugin_call(id.c_str(), function.c_str(), (text + "]").c_str(), "en");
    json::Value parsed;
    if (!json::parse(result, parsed) || !parsed.is_object()) return fail("the plugin did not answer");
    return result;
}

} // namespace

bool plugin_call(Engine& engine, const std::string& name, const json::Value& args, std::string& out) noexcept {
    const std::string id = str_arg(args, "id");
    if (name == "list_plugins") out = list_plugins(engine);
    else if (name == "install_plugin") out = install_plugin(engine, args);
    else if (name == "get_plugin") out = get_plugin(engine, id);
    else if (name == "remove_plugin") out = remove_plugin(engine, id);
    else if (name == "run_plugin_function") out = run_function(engine, id, args);
    else return false;
    return true;
}

} // namespace aurea::mcp_tools
