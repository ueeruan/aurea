// =============================================================================
//  Aurea / plugins / PluginCreator.cpp — a parte do motor da tela "Criar plugin"
//  (PluginCreator.hpp). Modelos, embutidos que entram numa pilha, mensagens do
//  instalador em linhas e o empacotador do rascunho.
// =============================================================================
#include "aurea/plugins/PluginCreator.hpp"

#include "aurea/effects/Effect.hpp"
#include "aurea/effects/EffectRegistry.hpp"
#include "aurea/export/ImageEncode.hpp"
#include "aurea/plugins/Plugin.hpp"
#include "aurea/plugins/PluginUi.hpp"
#include "aurea/project/Presets.hpp"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <utility>

namespace aurea::plugins::creator {

namespace fs = std::filesystem;

namespace {

std::string_view trim(std::string_view s) noexcept {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t' || s.front() == '\r')) s.remove_prefix(1);
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r')) s.remove_suffix(1);
    return s;
}

/// Nome de arquivo plausível numa mensagem ("main.frag", "aurea_header", "plugin.json").
bool file_like(std::string_view s) noexcept {
    if (s.empty() || s.size() > 128) return false;
    for (const char c : s)
        if (c == ' ' || c == '\t' || c == '\'' || c == '"' || c == '(' || c == ')') return false;
    return true;
}

/// "<arquivo>:<linha>:<texto>" → a mensagem. Falso = a linha não tem esse formato.
bool parse_located(std::string_view s, Message& out) {
    for (usize c = s.find(':'); c != std::string_view::npos; c = s.find(':', c + 1)) {
        usize e = c + 1;
        while (e < s.size() && std::isdigit(static_cast<unsigned char>(s[e]))) ++e;
        if (e == c + 1 || e >= s.size() || s[e] != ':' || e - c > 7) continue;
        const std::string_view file = s.substr(0, c);
        if (!file_like(file)) return false;
        out.file.assign(file);
        u32 line = 0;
        for (usize k = c + 1; k < e; ++k) line = line * 10 + static_cast<u32>(s[k] - '0');
        out.line = line;
        out.text.assign(trim(s.substr(e + 1)));
        return true;
    }
    return false;
}

std::string utf8(const fs::path& p) {
    const auto s = p.u8string();
    return std::string(s.begin(), s.end());
}

fs::path path_of(const std::string& s) {
    return fs::u8path(s);
}

bool read_file(const fs::path& p, usize maxBytes, std::string& out) {
    std::error_code ec;
    const auto size = fs::file_size(p, ec);
    if (ec || size > maxBytes) return false;
    std::ifstream f(p, std::ios::binary);
    if (!f) return false;
    out.assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
    return true;
}

// --- Modelos ---------------------------------------------------------------------
// Textos nos 8 idiomas do app. A tela escolhe o do aparelho e grava texto simples.
struct Loc {
    const char* pt; const char* en; const char* es; const char* ru;
    const char* hi; const char* id; const char* ar; const char* zh;
};

void write_loc(json::Writer& w, const Loc& l) {
    w.begin_object()
        .key("pt-BR").value(l.pt).key("en").value(l.en).key("es").value(l.es).key("ru").value(l.ru)
        .key("hi").value(l.hi).key("id").value(l.id).key("ar").value(l.ar).key("zh-Hans").value(l.zh)
        .end_object();
}

const Loc kAmount{"Intensidade", "Amount", "Intensidad", "Сила", "तीव्रता", "Intensitas", "الشدة", "强度"};
const Loc kColor{"Cor", "Color", "Color", "Цвет", "रंग", "Warna", "اللون", "颜色"};
const Loc kAmplitude{"Amplitude (px)", "Amplitude (px)", "Amplitud (px)", "Амплитуда (px)", "आयाम (px)", "Amplitudo (px)",
                     "السعة (px)", "幅度 (px)"};
const Loc kFrequency{"Frequência", "Frequency", "Frecuencia", "Частота", "आवृत्ति", "Frekuensi", "التردد", "频率"};
const Loc kSpeed{"Velocidade", "Speed", "Velocidad", "Скорость", "गति", "Kecepatan", "السرعة", "速度"};

const char* kTintShader =
    "// Tint: mixes the layer with a colour.\n"
    "// aurea_source = the layer (linear RGB, premultiplied alpha).\n"
    "// Every parameter is a name here: amount, tint.\n"
    "\n"
    "vec4 aurea_main(vec2 uv) {\n"
    "    vec4 c = texture(aurea_source, uv);\n"
    "    float luma = aurea_luma(c.rgb);\n"
    "    vec3 tinted = tint.rgb * luma;\n"
    "    return vec4(mix(c.rgb, tinted, amount), c.a);\n"
    "}\n";

const char* kWaveShader =
    "// Wave: moves each row sideways with a sine wave.\n"
    "// amplitude is in layer pixels: aurea_px_to_uv converts it to uv,\n"
    "// so the preview and the export match.\n"
    "\n"
    "vec4 aurea_main(vec2 uv) {\n"
    "    float phase = (uv.y * frequency - aurea.time.x * speed) * 2.0 * AUREA_PI;\n"
    "    vec2 offset = aurea_px_to_uv(vec2(sin(phase) * amplitude, 0.0));\n"
    "    return texture(aurea_source, uv + offset);\n"
    "}\n";

const char* kBlankShader =
    "// Blank effect: returns the layer unchanged.\n"
    "// aurea_source = the layer, uv = the pixel (0,0 top-left).\n"
    "\n"
    "vec4 aurea_main(vec2 uv) {\n"
    "    return texture(aurea_source, uv);\n"
    "}\n";

void begin_template(json::Writer& w, const char* id, const char* kind, const Loc& name, const char* icon) {
    w.begin_object().key("id").value(id).key("kind").value(kind).key("name");
    write_loc(w, name);
    w.key("manifest").begin_object()
        .key("aureaPlugin").value(static_cast<i64>(1))
        .key("version").value("1.0.0")
        .key("kind").value(kind)
        .key("icon").value(icon)
        .key("name");
    write_loc(w, name);
}

void float_param(json::Writer& w, const char* id, const Loc& label, f32 def, f32 min, f32 max) {
    w.begin_object().key("id").value(id).key("type").value("float").key("label");
    write_loc(w, label);
    w.key("default").value(def).key("min").value(min).key("max").value(max).end_object();
}

void one_pass(json::Writer& w) {
    w.key("passes").begin_array().begin_object().key("shader").value(kDraftShaderFile).end_object().end_array();
}

void write_stack_step(json::Writer& w, const char* effect, std::initializer_list<std::pair<const char*, f32>> values) {
    w.begin_object().key("effect").value(effect).key("set").begin_object();
    for (const auto& [param, value] : values) w.key(param).value(value);
    w.end_object().end_object();
}

const char* param_type_name(ParamType t) noexcept {
    switch (t) {
        case ParamType::Float: return "float";
        case ParamType::Int: return "int";
        case ParamType::Bool: return "bool";
        case ParamType::Enum: return "enum";
        case ParamType::Color: return "color";
        case ParamType::Angle: return "angle";
        case ParamType::Point2D: return "point";
        default: return nullptr;   // curva, degradê, referências, ponto 3D: sem valor fixo na tela
    }
}

bool allowed_extension(std::string_view name) noexcept {
    const usize dot = name.rfind('.');
    if (dot == std::string_view::npos) return false;
    std::string ext(name.substr(dot + 1));
    for (char& c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return ext == "json" || ext == "frag" || ext == "glsl" || ext == "png" || ext == "jpg" || ext == "jpeg";
}

} // namespace

std::vector<Message> parse_messages(std::string_view message) {
    std::vector<Message> out;
    while (!message.empty()) {
        const usize nl = message.find('\n');
        std::string_view line = trim(message.substr(0, nl));
        message = nl == std::string_view::npos ? std::string_view{} : message.substr(nl + 1);
        if (line.empty()) continue;
        Message m;
        // O instalador põe o arquivo na frente do log do glslang: "main.frag: main.frag:3: ...".
        const usize sep = line.find(": ");
        if (sep != std::string_view::npos && file_like(line.substr(0, sep)) && parse_located(line.substr(sep + 2), m)) {
            out.push_back(std::move(m));
            continue;
        }
        if (parse_located(line, m)) { out.push_back(std::move(m)); continue; }
        if (sep != std::string_view::npos && file_like(line.substr(0, sep)) && line.substr(0, sep).find('.') != std::string_view::npos) {
            m.file.assign(line.substr(0, sep));
            m.text.assign(trim(line.substr(sep + 2)));
        } else {
            m.text.assign(line);
        }
        out.push_back(std::move(m));
    }
    return out;
}

std::string messages_json(std::string_view message) {
    json::Writer w;
    w.begin_array();
    for (const Message& m : parse_messages(message))
        w.begin_object().key("file").value(m.file).key("line").value(m.line).key("text").value(m.text).end_object();
    w.end_array();
    return w.str();
}

std::string templates_json(const EffectRegistry& registry) {
    json::Writer w;
    w.begin_object().key("templates").begin_array();

    // Tingir: o "olá mundo" com uma régua e uma cor.
    begin_template(w, "shader.tint", "shader", {"Tingir", "Tint", "Teñir", "Тонирование", "रंगत", "Warnai", "تلوين", "着色"}, "brush");
    w.key("params").begin_array();
    float_param(w, "amount", kAmount, 0.6f, 0.0f, 1.0f);
    w.begin_object().key("id").value("tint").key("type").value("color").key("label");
    write_loc(w, kColor);
    w.key("default").value("#FFB347").end_object();
    w.end_array();
    one_pass(w);
    w.end_object().key("shader").value(kTintShader).end_object();

    // Onda: deslocamento em px com o tempo (margem para a onda sair da caixa).
    begin_template(w, "shader.wave", "shader", {"Onda", "Wave", "Onda", "Волна", "लहर", "Gelombang", "موجة", "波浪"}, "waveform");
    w.key("params").begin_array();
    float_param(w, "amplitude", kAmplitude, 12.0f, 0.0f, 100.0f);
    float_param(w, "frequency", kFrequency, 4.0f, 0.5f, 20.0f);
    float_param(w, "speed", kSpeed, 1.0f, 0.0f, 10.0f);
    w.end_array();
    one_pass(w);
    w.key("margin").value(100.0f).end_object().key("shader").value(kWaveShader).end_object();

    // Em branco: só a camada, para quem já sabe o que quer escrever.
    begin_template(w, "shader.blank", "shader", {"Em branco", "Blank", "En blanco", "Пустой", "खाली", "Kosong", "فارغ", "空白"}, "wand");
    w.key("params").begin_array().end_array();
    one_pass(w);
    w.end_object().key("shader").value(kBlankShader).end_object();

    // Pilha: efeitos do app com valores fixos, sem código.
    begin_template(w, "stack.soft", "stack",
                   {"Pilha suave", "Soft stack", "Pila suave", "Мягкий стек", "सॉफ्ट स्टैक", "Tumpukan lembut", "مكدس ناعم", "柔和堆叠"},
                   "layers");
    w.key("params").begin_array().end_array();
    w.key("stack").begin_array();
    write_stack_step(w, "aurea.blur.gaussian", {{"blurriness", 4.0f}});
    write_stack_step(w, "aurea.light.glow", {{"threshold", 55.0f}, {"radius", 40.0f}, {"intensity", 1.0f}});
    write_stack_step(w, "aurea.color.saturation", {{"saturation", -15.0f}});
    w.end_array();
    w.end_object().key("shader").value("").end_object();
    w.end_array();

    w.key("icons").begin_array();
    for (const std::string_view icon : icon_names()) w.value(icon);
    w.end_array();

    // Os embutidos que entram numa pilha, com os ids dos parâmetros (a tela
    // pega rótulo, faixa e padrão da declaração do tipo, já traduzidos).
    w.key("stackable").begin_array();
    for (u32 i = 0; i < registry.count(); ++i) {
        if (registry.retired_at(i)) continue;
        const Effect& fx = registry.at(i);
        const EffectInfo& info = fx.info();
        if (!info.key || !stackable_effect(info.key)) continue;
        const ParameterRegistry& params = registry.params_at(i);
        w.begin_object().key("key").value(info.key).key("type").value(static_cast<i64>(fx.type_id()))
            .key("name").value(info.name).key("category").value(info.category ? info.category : "")
            .key("params").begin_array();
        for (u32 p = 0; p < params.count(); ++p) {
            const ParamSpec& spec = params.at(p);
            const char* type = param_type_name(spec.type);
            if (!type || (spec.flags & kParamHidden) || !spec.id || !*spec.id) continue;
            w.begin_object().key("i").value(p).key("id").value(spec.id).key("t").value(type).end_object();
        }
        w.end_array().end_object();
    }
    w.end_array();
    w.end_object();
    return w.str();
}

bool check_draft_extras(const std::string& folder, std::string& error) {
    std::string text;
    if (!read_file(path_of(folder) / "plugin.json", kMaxManifestBytes, text)) {
        error = "plugin.json ausente ou ilegivel no rascunho";
        return false;
    }
    json::Value root;
    std::string jsonError;
    if (!json::parse(text, root, &jsonError) || !root.is_object()) {
        error = "plugin.json invalido: " + (jsonError.empty() ? std::string("JSON malformado") : jsonError);
        return false;
    }
    const json::Value* kind = root.get("kind");
    if (!kind || !kind->is_string() || (kind->string != "shader" && kind->string != "stack")) {
        error = "plugin.json: o criador do app faz plugins \"shader\" e \"stack\"";
        return false;
    }
    // Segurança: o rascunho não leva script nem interface (esses seguem o
    // fluxo de instalação com consentimento de sempre, vindos de fora).
    for (const char* key : {"script", "frameScript", "ui", "permissions", "compute"}) {
        if (root.get(key)) {
            error = std::string("plugin.json: \"") + key + "\" nao entra num plugin criado no app";
            return false;
        }
    }
    if (const json::Value* icon = root.get("icon")) {
        if (!icon->is_string() || !valid_icon(icon->string)) {
            error = "plugin.json: \"icon\" desconhecido (use um dos icones da lista)";
            return false;
        }
    }
    return true;
}

Status pack_folder(const std::string& folder, const std::string& outPath, std::string& error) {
    const fs::path root = path_of(folder);
    std::error_code ec;
    if (!fs::is_directory(root, ec)) {
        error = "pasta do rascunho nao encontrada";
        return Status{Errc::NotFound};
    }
    std::vector<std::pair<std::string, fs::path>> files;
    // Sem exceções no motor: o laço usa o incremento com error_code.
    for (fs::directory_iterator it(root, ec), end; !ec && it != end; it.increment(ec)) {
        std::error_code fileEc;
        if (!it->is_regular_file(fileEc)) continue;
        const std::string name = utf8(it->path().filename());
        if (name.empty() || name[0] == '.' || !allowed_extension(name)) continue;
        files.emplace_back(name, it->path());
    }
    if (ec) {
        error = "nao foi possivel ler a pasta do rascunho";
        return Status{Errc::IoError};
    }
    // plugin.json primeiro (o leitor da loja e o instalador o acham de cara).
    std::sort(files.begin(), files.end(), [](const auto& a, const auto& b) {
        if ((a.first == "plugin.json") != (b.first == "plugin.json")) return a.first == "plugin.json";
        return a.first < b.first;
    });
    if (files.empty() || files.front().first != "plugin.json") {
        error = "plugin.json ausente no rascunho";
        return Status{Errc::NotFound};
    }
    if (files.size() > kMaxDraftFiles) {
        error = "arquivos demais no rascunho (limite " + std::to_string(kMaxDraftFiles) + ")";
        return Status{Errc::BudgetExceeded};
    }
    StoredZipWriter zip;
    if (const Status s = zip.open(outPath.c_str()); !s.ok()) {
        error = "nao foi possivel criar o pacote";
        return s;
    }
    for (const auto& [name, path] : files) {
        std::string bytes;
        const bool image = !name.ends_with(".json") && !name.ends_with(".frag") && !name.ends_with(".glsl");
        if (!read_file(path, image ? kMaxTextureBytes : kMaxShaderBytes, bytes)) {
            zip.abort();
            error = "nao foi possivel ler " + name + " (ou ele e grande demais)";
            return Status{Errc::IoError};
        }
        if (const Status s = zip.add(name, reinterpret_cast<const u8*>(bytes.data()), bytes.size()); !s.ok()) {
            zip.abort();
            error = "nao foi possivel gravar o pacote";
            return s;
        }
    }
    if (const Status s = zip.finish(); !s.ok()) {
        error = "nao foi possivel gravar o pacote";
        return s;
    }
    return OkStatus;
}

std::string report_json(bool ok, std::string_view code, std::string_view message, f32 ms, u32 width, u32 height) {
    json::Writer w;
    w.begin_object().key("ok").value(ok).key("code").value(code).key("message").value(message).key("errors").begin_array();
    for (const Message& m : parse_messages(message))
        w.begin_object().key("file").value(m.file).key("line").value(m.line).key("text").value(m.text).end_object();
    w.end_array().key("ms").value(ms).key("width").value(width).key("height").value(height).end_object();
    return w.str();
}

} // namespace aurea::plugins::creator
