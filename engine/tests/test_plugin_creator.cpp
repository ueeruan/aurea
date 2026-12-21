// =============================================================================
//  "Criar plugin" dentro do app (plugins/PluginCreator.hpp, 20/12/2026).
//
//  Os modelos que a tela oferece passam pela MESMA conferência da instalação
//  (manifesto, glslang, pilha contra os embutidos), o pacote que o app grava
//  instala pelo instalador de sempre, um shader com erro devolve arquivo,
//  linha e texto para o editor marcar, e o rascunho nunca toca na pasta de
//  plugins nem no catálogo. Sem GPU: a prévia com imagem é do aparelho.
// =============================================================================
#include "TestFramework.hpp"

#include "aurea/Engine.hpp"
#include "aurea/effects/EffectRegistry.hpp"
#include "aurea/plugins/PluginCreator.hpp"
#include "aurea/plugins/PluginManager.hpp"
#include "aurea/project/Presets.hpp"

#include <atomic>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

using namespace aurea;
namespace fs = std::filesystem;
namespace creator = aurea::plugins::creator;

namespace {

fs::path fresh(const char* name) {
    static std::atomic<u32> counter{0};
    const fs::path p = fs::temp_directory_path() / ("aurea-creator-" + std::string(name) + "-" + std::to_string(++counter)
                                                    + "-" + std::to_string(std::time(nullptr)));
    std::error_code ec;
    fs::remove_all(p, ec);
    fs::create_directories(p, ec);
    return p;
}

std::string str(const fs::path& p) {
    const auto s = p.u8string();
    return std::string(s.begin(), s.end());
}

void write(const fs::path& p, const std::string& text) {
    std::ofstream f(p, std::ios::binary);
    f.write(text.data(), static_cast<std::streamsize>(text.size()));
}

/// Serializa um json::Value de volta (só o que os modelos usam).
void dump(const json::Value& v, json::Writer& w) {
    switch (v.type) {
        case json::Value::Type::Null: w.null(); break;
        case json::Value::Type::Bool: w.value(v.boolean); break;
        case json::Value::Type::Number: w.value(v.number); break;
        case json::Value::Type::String: w.value(v.string); break;
        case json::Value::Type::Array:
            w.begin_array();
            for (const auto& x : v.array) dump(x, w);
            w.end_array();
            break;
        case json::Value::Type::Object:
            w.begin_object();
            for (const auto& [k, x] : v.object) { w.key(k); dump(x, w); }
            w.end_object();
            break;
    }
}

/// O rascunho como a tela grava: o manifesto do modelo + id + o shader.
void write_draft(const fs::path& dir, const json::Value& manifest, const std::string& id, const std::string& shader) {
    json::Writer w;
    w.begin_object().key("id").value(id);
    for (const auto& [k, x] : manifest.object) { w.key(k); dump(x, w); }
    w.end_object();
    write(dir / "plugin.json", w.str());
    if (!shader.empty()) write(dir / creator::kDraftShaderFile, shader);
}

struct Cpu {
    EffectRegistry effects;
    plugins::PluginManager manager{effects};
    fs::path dir = fresh("instalados");
    Cpu() {
        register_builtin_effects(effects);
        manager.set_directory(str(dir));
    }
    ~Cpu() {
        manager.shutdown();
        std::error_code ec;
        fs::remove_all(dir, ec);
    }
};

const char* kTintManifest =
    "{\"aureaPlugin\":1,\"id\":\"com.teste.erro\",\"version\":\"1.0.0\",\"name\":\"Erro\",\"kind\":\"shader\",\"icon\":\"brush\","
    "\"params\":[{\"id\":\"amount\",\"type\":\"float\",\"default\":0.5}],\"passes\":[{\"shader\":\"main.frag\"}]}";

} // namespace

AUREA_TEST(PluginCreator, EveryTemplatePassesTheInstallerAndItsPackageInstalls) {
    Cpu cpu;
    json::Value info;
    AUREA_CHECK(json::parse(creator::templates_json(cpu.effects), info));
    const json::Value* templates = info.get("templates");
    AUREA_CHECK(templates && templates->is_array() && templates->array.size() >= 4);
    if (!templates) return;
    u32 shaders = 0, stacks = 0, n = 0;
    for (const json::Value& t : templates->array) {
        const json::Value* kind = t.get("kind");
        const json::Value* manifest = t.get("manifest");
        const json::Value* shader = t.get("shader");
        AUREA_CHECK(kind && manifest && manifest->is_object() && shader && shader->is_string());
        if (!kind || !manifest || !shader) continue;
        (kind->string == "stack" ? stacks : shaders) += 1;
        // O nome vem nos 8 idiomas do app.
        const json::Value* name = t.get("name");
        AUREA_CHECK(name && name->get("pt-BR") && name->get("en") && name->get("ar") && name->get("zh-Hans"));
        const fs::path draft = fresh("modelo");
        const std::string id = "com.teste.modelo" + std::to_string(++n);
        write_draft(draft, *manifest, id, shader->string);
        std::string error;
        AUREA_CHECK_MSG(creator::check_draft_extras(str(draft), error), error.c_str());
        const auto checked = cpu.manager.check_draft(str(draft), {});
        AUREA_CHECK_MSG(checked.ok(), std::string(checked.status().detail()).c_str());
        // A conferência não instala nada nem deixa cache no rascunho.
        AUREA_CHECK(cpu.manager.list().size() == n - 1);
        AUREA_CHECK(!fs::exists(draft / ".cache"));
        const fs::path package = draft / "saida.aureaplugin";
        AUREA_CHECK_MSG(creator::pack_folder(str(draft), str(package), error).ok(), error.c_str());
        const auto installed = cpu.manager.install(str(package), {});
        AUREA_CHECK_MSG(installed.ok(), std::string(installed.status().detail()).c_str());
        AUREA_CHECK(cpu.effects.find(effect_type_id("plugin." + id)) != nullptr);
        std::error_code ec;
        fs::remove_all(draft, ec);
    }
    AUREA_CHECK(shaders >= 3);
    AUREA_CHECK(stacks >= 1);
    const json::Value* icons = info.get("icons");
    AUREA_CHECK(icons && icons->is_array() && !icons->array.empty());
}

AUREA_TEST(PluginCreator, BrokenShaderGivesFileLineAndText) {
    Cpu cpu;
    const fs::path draft = fresh("quebrado");
    write(draft / "plugin.json", kTintManifest);
    write(draft / "main.frag", "vec4 aurea_main(vec2 uv) {\n"
                               "    vec4 c = texture(aurea_source, uv);\n"
                               "    return c * naoExiste;\n"
                               "}\n");
    const auto checked = cpu.manager.check_draft(str(draft), {});
    AUREA_CHECK(!checked.ok());
    const std::string detail(checked.status().detail());
    std::printf("\n    erro: %s", detail.c_str());
    const auto messages = creator::parse_messages(detail);
    AUREA_CHECK(!messages.empty());
    if (!messages.empty()) {
        AUREA_CHECK_EQ(messages[0].file, std::string("main.frag"));
        AUREA_CHECK_EQ(messages[0].line, 3u);
        AUREA_CHECK(messages[0].text.find("naoExiste") != std::string::npos);
    }
    // Erro sem linha (pilha) também vira uma linha com o arquivo.
    const auto stack = creator::parse_messages("plugin.json: stack[0] (aurea.nao.existe): efeito embutido desconhecido");
    AUREA_CHECK_EQ(stack.size(), static_cast<usize>(1));
    if (!stack.empty()) {
        AUREA_CHECK_EQ(stack[0].file, std::string("plugin.json"));
        AUREA_CHECK_EQ(stack[0].line, 0u);
    }
    // Duas linhas de erro do glslang, o prefixo do instalador só na primeira.
    const auto two = creator::parse_messages("main.frag: main.frag:3: 'a' : undeclared identifier\nmain.frag:7: 'b' : syntax error");
    AUREA_CHECK_EQ(two.size(), static_cast<usize>(2));
    if (two.size() == 2) {
        AUREA_CHECK_EQ(two[0].line, 3u);
        AUREA_CHECK_EQ(two[1].line, 7u);
        AUREA_CHECK_EQ(two[1].text, std::string("'b' : syntax error"));
    }
    const std::string asJson = creator::messages_json("main.frag:12: 'x' : erro");
    AUREA_CHECK(asJson.find("\"line\":12") != std::string::npos);
    std::error_code ec;
    fs::remove_all(draft, ec);
}

AUREA_TEST(PluginCreator, StackableListFollowsTheInstallerRule) {
    EffectRegistry effects;
    register_builtin_effects(effects);
    json::Value info;
    AUREA_CHECK(json::parse(creator::templates_json(effects), info));
    const json::Value* list = info.get("stackable");
    AUREA_CHECK(list && list->is_array() && list->array.size() > 50);
    if (!list) return;
    bool gaussian = false;
    for (const json::Value& fx : list->array) {
        const std::string key = fx.get("key") ? fx.get("key")->string : "";
        AUREA_CHECK_MSG(creator::stackable_effect(key), key.c_str());
        AUREA_CHECK(!key.starts_with("aurea.time.") && !key.starts_with("plugin."));
        if (key == "aurea.blur.gaussian") {
            const json::Value* params = fx.get("params");
            for (const json::Value& p : params ? params->array : std::vector<json::Value>{})
                if (p.get("id") && p.get("id")->string == "blurriness") gaussian = p.get("t") && p.get("t")->string == "float";
        }
    }
    AUREA_CHECK_MSG(gaussian, "o desfoque gaussiano entra com o parametro blurriness");
    AUREA_CHECK(!creator::stackable_effect("aurea.time.echo"));
}

AUREA_TEST(PluginCreator, DraftRefusesScriptsUnknownIconsAndOtherKinds) {
    const fs::path draft = fresh("extras");
    std::string error;
    auto with = [&](const std::string& extra) {
        write(draft / "plugin.json", "{\"aureaPlugin\":2,\"id\":\"com.teste.x\",\"version\":\"1.0.0\",\"name\":\"X\"," + extra + "}");
        error.clear();
        return creator::check_draft_extras(str(draft), error);
    };
    AUREA_CHECK(with("\"kind\":\"shader\",\"icon\":\"sparkles\""));
    AUREA_CHECK(!with("\"kind\":\"shader\",\"icon\":\"nao-existe\"") && error.find("icon") != std::string::npos);
    AUREA_CHECK(!with("\"kind\":\"panel\"") && error.find("shader") != std::string::npos);
    AUREA_CHECK(!with("\"kind\":\"shader\",\"script\":\"main.js\"") && error.find("script") != std::string::npos);
    AUREA_CHECK(!with("\"kind\":\"stack\",\"permissions\":{\"network\":[\"x.com\"]}"));
    // O pacote leva só os arquivos de plugin da pasta, sem ocultos.
    write(draft / "plugin.json", kTintManifest);
    write(draft / "main.frag", "vec4 aurea_main(vec2 uv) { return texture(aurea_source, uv); }\n");
    write(draft / ".rascunho", "x");
    write(draft / "notas.txt", "x");
    const fs::path out = draft / "p.aureaplugin";
    AUREA_CHECK(creator::pack_folder(str(draft), str(out), error).ok());
    std::ifstream f(out, std::ios::binary);
    const std::string zip((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    AUREA_CHECK(zip.find("plugin.json") != std::string::npos && zip.find("main.frag") != std::string::npos);
    AUREA_CHECK(zip.find("notas.txt") == std::string::npos && zip.find(".rascunho") == std::string::npos);
    AUREA_CHECK_EQ(zip.find("plugin.json"), static_cast<usize>(30));   // a primeira entrada
    std::error_code ec;
    fs::remove_all(draft, ec);
}

AUREA_TEST(PluginCreator, EngineDraftPreviewChecksWithoutInstalling) {
    const fs::path plugins = fresh("motor-plugins");
    const fs::path draft = fresh("motor-rascunho");
    Engine e;
    EngineConfig cfg;
    cfg.workerCount = 2;
    cfg.memoryBudgetBytes = 64ull * 1024 * 1024;
    cfg.disableAutosave = true;
    cfg.pluginDirectory = str(plugins);
    AUREA_CHECK(e.initialize(cfg).ok());
    write(draft / "plugin.json", kTintManifest);
    write(draft / "main.frag", "vec4 aurea_main(vec2 uv) {\n    return texture(aurea_source, uv) * amount;\n}\n");
    std::vector<u8> rgba;
    u32 w = 0, h = 0;
    json::Value report;
    AUREA_CHECK(json::parse(e.preview_plugin_draft(str(draft).c_str(), 256, 256, rgba, w, h), report));
    AUREA_CHECK(report.get("ok") && report.get("ok")->boolean);
    // Rascunho conferido não é plugin instalado.
    AUREA_CHECK_EQ(e.plugins_json(), std::string("[]"));
    // Erro: o relatório traz a linha para o editor.
    write(draft / "main.frag", "vec4 aurea_main(vec2 uv) {\n    float x = 1.0;\n    return vec4(y);\n}\n");
    AUREA_CHECK(json::parse(e.preview_plugin_draft(str(draft).c_str(), 256, 256, rgba, w, h), report));
    AUREA_CHECK(report.get("ok") && !report.get("ok")->boolean);
    AUREA_CHECK(report.get("code") && report.get("code")->string == "shader");
    const json::Value* errors = report.get("errors");
    AUREA_CHECK(errors && errors->is_array() && !errors->array.empty());
    if (errors && !errors->array.empty()) {
        const json::Value& first = errors->array[0];
        AUREA_CHECK(first.get("line") && first.get("line")->number == 3.0);
        AUREA_CHECK(first.get("file") && first.get("file")->string == "main.frag");
    }
    AUREA_CHECK(rgba.empty() && w == 0 && h == 0);
    // Empacotar recusa o rascunho quebrado e aceita o corrigido.
    const fs::path out = draft / "x.aureaplugin";
    AUREA_CHECK(json::parse(e.pack_plugin_draft(str(draft).c_str(), str(out).c_str()), report));
    AUREA_CHECK(report.get("ok") && !report.get("ok")->boolean && !fs::exists(out));
    write(draft / "main.frag", "vec4 aurea_main(vec2 uv) {\n    return texture(aurea_source, uv) * amount;\n}\n");
    AUREA_CHECK(json::parse(e.pack_plugin_draft(str(draft).c_str(), str(out).c_str()), report));
    AUREA_CHECK(report.get("ok") && report.get("ok")->boolean && fs::exists(out));
    // O pacote instala pelo caminho de sempre.
    const auto installed = e.install_plugin(str(out).c_str());
    AUREA_CHECK_MSG(installed.ok(), std::string(installed.status().detail()).c_str());
    AUREA_CHECK(e.plugins_json().find("com.teste.erro") != std::string::npos);
    const std::string infoJson = e.plugin_creator_info();
    AUREA_CHECK(infoJson.find("\"stackable\"") != std::string::npos && infoJson.find("shader.tint") != std::string::npos);
    e.mark_plugins_healthy();
    e.shutdown();
    std::error_code ec;
    fs::remove_all(draft, ec);
    fs::remove_all(plugins, ec);
}
