// =============================================================================
//  Aurea / engine / EnginePluginCreator.cpp — "Criar plugin" dentro do app
//  (20/12/2026). O lado do Engine de plugins/PluginCreator.hpp: a conferência
//  do rascunho com a GPU do motor (os mesmos ganchos da instalação) e a prévia
//  ao vivo, desenhada com os padrões sobre a foto/cartela das prévias de efeito.
// =============================================================================
#include "aurea/Engine.hpp"
#include "aurea/effects/EffectRegistry.hpp"
#include "aurea/plugins/PluginCreator.hpp"
#include "aurea/plugins/PluginSimulation.hpp"
#include "aurea/render/ShaderLibrary.hpp"

#include <algorithm>
#include <chrono>
#include <thread>

namespace aurea {

namespace {

std::string status_text(const Status& s) {
    std::string text(s.detail());
    if (text.empty()) text = std::string(s.message());
    if (text.empty()) text = std::string(to_string(s.code()));
    return text;
}

} // namespace

std::string Engine::plugin_creator_info() const {
    return plugins::creator::templates_json(effectRegistry_);
}

std::string Engine::preview_plugin_draft(const char* folder, u32 width, u32 height, std::vector<u8>& out,
                                         u32& outWidth, u32& outHeight) noexcept {
    out.clear();
    outWidth = outHeight = 0;
    using plugins::creator::report_json;
    if (!folder || !*folder) return report_json(false, "argument", "pasta do rascunho vazia", -1.0f, 0, 0);
    if (!plugins_ || state_ == EngineState::Uninitialized) return report_json(false, "engine", "motor nao inicializado", -1.0f, 0, 0);
    {
        std::string error;
        if (!plugins::creator::check_draft_extras(folder, error)) return report_json(false, "manifest", error, -1.0f, 0, 0);
    }
    const u32 askW = std::clamp<u32>(width, 16, 1024);
    const u32 askH = std::clamp<u32>(height, 16, 1024);

    plugins::InstallHooks hooks;
    hooks.memoryReady = [this](std::string& error) { return plugin_memory_ready(error); };
    hooks.supportsCompute = [this](const plugins::ComputeDecl& compute) {
        std::lock_guard<std::mutex> rl(renderMutex_);
        return gpu_ && plugins::simulation_supported(gpu_->capabilities(), compute);
    };
    hooks.compileOnBackend = [this](const runtime_shaders::Source& shader) -> std::string {
        std::lock_guard<std::mutex> rl(renderMutex_);
        if (!gpu_) return {};
        ShaderDesc desc;
        desc.stage = shader.stage;
        desc.spirv = shader.spirv.data();
        desc.spirvBytes = shader.spirv.size() * sizeof(u32);
        desc.debugName = shader.name.c_str();
        std::string error;
        auto created = gpu_->create_runtime_shader(desc, &error);
        if (!created.ok()) return error.empty() ? std::string(to_string(created.code())) : error;
        gpu_->destroy_shader(*created);
        return {};
    };
    // O quadro de teste da instalação, no tamanho da prévia: mede o custo e
    // devolve a imagem. Espera o preview do editor soltar a GPU (até ~2 s).
    hooks.testRender = [&](const EffectRegistry& registry, EffectTypeId typeId, f32& ms, std::string& error) {
        ms = -1.0f;
        for (u32 attempt = 0; attempt < 100; ++attempt) {
            const bool busy = exportActive_.load(std::memory_order_acquire)
                           || livePreviewGraphActive_.load(std::memory_order_acquire)
                           || offscreenReaders_.load(std::memory_order_acquire);
            if (!busy) {
                std::unique_lock<std::mutex> rl(renderMutex_, std::defer_lock);
                if (lock_render_for_ui(rl, kUiSurfaceWaitMs)) {
                    if (!gpu_ || !renderer_.ready()) return true;   // sem GPU: valeu a compilação
                    if (!renderer_.preview_graph_pending() && !offscreenReaders_.load(std::memory_order_acquire)
                        && poll_export_gpu_locked().ok()) {
                        const u32 maxTex = std::min<u32>(gpu_->capabilities().maxTexture2D,
                                                         std::max<u32>(16, caps_.policy().effectPreviewMaxSide * 2));
                        u32 w = askW, h = askH;
                        if (w > maxTex || h > maxTex) {
                            const f32 k = static_cast<f32>(maxTex) / static_cast<f32>(std::max(w, h));
                            w = std::max<u32>(1, static_cast<u32>(static_cast<f32>(w) * k));
                            h = std::max<u32>(1, static_cast<u32>(static_cast<f32>(h) * k));
                        }
                        ShaderLibrary& lib = renderer_.shaders();
                        lib.begin_transient();
                        // 1º quadro cria os pipelines; o 2º mede (como na instalação).
                        Status s = renderer_.render_effect_preview(registry, typeId, w, h, out, false, true);
                        if (s.ok()) {
                            const auto t0 = std::chrono::steady_clock::now();
                            s = renderer_.render_effect_preview(registry, typeId, w, h, out, false, true);
                            ms = std::chrono::duration<f32, std::milli>(std::chrono::steady_clock::now() - t0).count();
                        }
                        lib.end_transient(caps_.tier() == DeviceTier::Low ? 16u : 48u);
                        if (!s.ok()) {
                            out.clear();
                            error = status_text(s);
                            const std::string& why = renderer_.shaders().last_error();
                            if (!why.empty()) error += " (" + why + ")";
                            return false;
                        }
                        if (gpu_->is_device_lost()) {
                            out.clear();
                            error = "a GPU reiniciou durante o quadro de teste (laco infinito ou shader pesado demais)";
                            return false;
                        }
                        outWidth = w;
                        outHeight = h;
                        return true;
                    }
                }
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
        error = "a GPU esta ocupada (preview ou export); tente de novo";
        return false;
    };
    const Result<f32> checked = plugins_->check_draft(folder, hooks);
    if (!checked.ok()) {
        out.clear();
        outWidth = outHeight = 0;
        const Status& s = checked.status();
        const char* code = s.code() == Errc::ShaderCompileFailed ? "shader" : s.code() == Errc::PipelineCompileFailed ? "render"
                         : s.code() == Errc::Timeout ? "slow" : "manifest";
        return report_json(false, code, status_text(s), -1.0f, 0, 0);
    }
    return report_json(true, "", "", *checked, outWidth, outHeight);
}

std::string Engine::pack_plugin_draft(const char* folder, const char* outPath) noexcept {
    using plugins::creator::report_json;
    if (!folder || !*folder || !outPath || !*outPath) return report_json(false, "argument", "caminho vazio", -1.0f, 0, 0);
    if (!plugins_) return report_json(false, "engine", "motor nao inicializado", -1.0f, 0, 0);
    std::string error;
    if (!plugins::creator::check_draft_extras(folder, error)) return report_json(false, "manifest", error, -1.0f, 0, 0);
    // Sem GPU: manifesto, glslang e a pilha contra os embutidos. A GPU confere
    // de novo na instalação (o pacote pode ir para outro aparelho).
    const Result<f32> checked = plugins_->check_draft(folder, {});
    if (!checked.ok()) {
        const Status& s = checked.status();
        return report_json(false, s.code() == Errc::ShaderCompileFailed ? "shader" : "manifest", status_text(s), -1.0f, 0, 0);
    }
    if (const Status packed = plugins::creator::pack_folder(folder, outPath, error); !packed.ok())
        return report_json(false, "pack", error.empty() ? status_text(packed) : error, -1.0f, 0, 0);
    return report_json(true, "", "", -1.0f, 0, 0);
}

} // namespace aurea
