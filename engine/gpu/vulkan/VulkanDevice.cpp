// =============================================================================
//  Instância, dispositivo, capacidades, contextos de frame e ciclo de vida.
// =============================================================================
#include "VulkanBackend.hpp"
#include "aurea/core/Log.hpp"
#include "aurea/project/FileIO.hpp"

#include <cstdlib>
#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>
#if defined(__ANDROID__)
#include <signal.h>
#include <sys/system_properties.h>
#endif
#if !defined(_WIN32)
#include <unistd.h>
#endif

namespace aurea::vk {
namespace {

std::atomic<u32> gValidationErrors{0};
std::atomic<u32> gValidationWarnings{0};

bool has_extension(const std::vector<VkExtensionProperties>& list, const char* name) {
    for (const VkExtensionProperties& e : list) {
        if (std::strcmp(e.extensionName, name) == 0) return true;
    }
    return false;
}

VKAPI_ATTR VkBool32 VKAPI_CALL debug_callback(VkDebugUtilsMessageSeverityFlagBitsEXT severity,
                                              VkDebugUtilsMessageTypeFlagsEXT,
                                              const VkDebugUtilsMessengerCallbackDataEXT* data, void*) {
    // Erro de validação é bug. Aviso de sincronização também: não se ignora.
    if (severity >= VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT) {
        gValidationErrors.fetch_add(1, std::memory_order_relaxed);
        AUREA_LOG_ERROR("validacao: %s", data && data->pMessage ? data->pMessage : "?");
    } else if (severity >= VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT) {
        gValidationWarnings.fetch_add(1, std::memory_order_relaxed);
        AUREA_LOG_WARN("validacao: %s", data && data->pMessage ? data->pMessage : "?");
    }
    return VK_FALSE;
}

} // namespace

Backend::~Backend() { shutdown(); }

u32 Backend::validation_errors() noexcept { return gValidationErrors.load(std::memory_order_relaxed); }
u32 Backend::validation_warnings() noexcept { return gValidationWarnings.load(std::memory_order_relaxed); }

// Dispositivo perdido durante um quadro de export sem fatia: vale para o resto
// do processo (a recuperação reinicializa o MESMO backend) e, pelo arquivo no
// diretório do cache, para as próximas aberturas do app neste aparelho/driver.
namespace {
/// Passes por envio do export depois de uma perda neste processo (0 = nenhuma).
std::atomic<u32> gExportSplitAfterLoss{0};
bool read_whole(const std::string& path, std::vector<u8>& out) noexcept;
} // namespace

bool Backend::note_device_lost(VkResult r) noexcept {
    if (r == VK_ERROR_DEVICE_LOST) {
        if (!deviceLost_) {
            AUREA_LOG_ERROR("vulkan: dispositivo perdido");
            // 1.0.7.1: também com a fatia preventiva (8 passes): só o passe a
            // passe já é o mais fino, e aí lembrar não muda nada.
            if (lastSubmitted_ && lastSubmitted_->offscreen && passesPerCommandBuffer_ != 1)
                remember_export_loss(passesPerCommandBuffer_);
        }
        deviceLost_ = true;
        return true;
    }
    return false;
}

std::string Backend::export_split_identity() const {
    char id[96];
    std::snprintf(id, sizeof(id), "%08x:%08x:%s|", caps_.vendorId, caps_.deviceId, caps_.driverInfo.c_str());
    return id;
}

std::string Backend::export_split_marker_path() const {
    if (!config_.cacheDirectory || !*config_.cacheDirectory) return {};
    return std::string(config_.cacheDirectory) + "/aurea_vk_export_split.txt";
}

void Backend::remember_export_loss(u32 lostAtPasses) noexcept {
    const u32 next = export_passes_after_loss(lostAtPasses);
    // Nunca afrouxa o que este processo já aprendeu (8 depois de 1 não volta).
    u32 known = gExportSplitAfterLoss.load(std::memory_order_acquire);
    const u32 kept = known && known < next ? known : next;
    gExportSplitAfterLoss.store(kept, std::memory_order_release);
    AUREA_LOG_WARN("vulkan: dispositivo perdido num quadro de export (%u passe(s) por envio); o export deste aparelho "
                   "passa a enviar %u passe(s) por vez", lostAtPasses, kept);
    if (splitMarkerPath_.empty()) return;
    // "<identidade do driver><passes>": arquivo antigo (só a identidade) = 8.
    const std::string body = export_split_identity() + std::to_string(kept);
    (void)fileio::write_atomic(splitMarkerPath_, body.data(), body.size());
}

void Backend::forget_export_loss_for_tests() noexcept {
    gExportSplitAfterLoss.store(0, std::memory_order_release);
}

// =============================================================================
// 1.0.6: guarda de travamento do driver (ver VulkanBackend.hpp)
//
// Marcador (aurea_vk_guard.txt): "<16 hex> <nome>\n" enquanto uma chamada
// arriscada está no driver, "0000000000000000\n" fora dela. Escrito com
// fwrite+fflush (vai para o kernel: sobrevive à morte do processo; não precisa
// de fsync — desligar o aparelho no meio só perde uma contagem).
// Lista (aurea_vk_blocklist.txt): 1ª linha = identidade do driver
// (export_split_identity), depois "<16 hex> <mortes> <nome>" por chave.
// =============================================================================
namespace {
constexpr usize kGuardRecordBytes = 64;   // registro de tamanho fixo: sobrescreve sem truncar
// Byte do registro que o tratador de sinal marca com 'C': o processo morreu
// por SIGSEGV/SIGBUS/SIGILL/SIGFPE DENTRO da chamada guardada. Morte por
// SIGKILL (LMK, usuario fechando, ANR) nao marca e nao conta: senao um app
// fechado no meio do pre-aquecimento bloquearia um pipeline sadio.
constexpr usize kGuardCrashFlag = kGuardRecordBytes - 2;

#if defined(__ANDROID__)
std::atomic<int> gGuardFd{-1};
std::atomic<bool> gGuardArmed{false};
constexpr int kGuardSignals[] = {SIGSEGV, SIGBUS, SIGILL, SIGFPE};
constexpr usize kGuardSignalCount = sizeof(kGuardSignals) / sizeof(kGuardSignals[0]);
struct sigaction gGuardPrevious[kGuardSignalCount];
std::atomic<bool> gGuardHandlersInstalled{false};

void guard_signal(int sig, siginfo_t* info, void*) {
    if (gGuardArmed.load(std::memory_order_relaxed)) {
        const int fd = gGuardFd.load(std::memory_order_relaxed);
        if (fd >= 0) {
            const char crashed = 'C';
            (void)pwrite(fd, &crashed, 1, static_cast<off_t>(kGuardCrashFlag));
        }
    }
    // Devolve o sinal a quem estava antes (debuggerd/Crashlytics, via
    // libsigchain): restaura o tratador anterior e retorna; a instrucao que
    // falhou executa de novo e cai nele com o contexto verdadeiro. Sinal
    // mandado por kill/tgkill nao se repete sozinho: reenvia.
    for (usize i = 0; i < kGuardSignalCount; ++i) {
        if (kGuardSignals[i] != sig) continue;
        (void)sigaction(sig, &gGuardPrevious[i], nullptr);
        if (!info || info->si_code <= 0) (void)raise(sig);
        return;
    }
}

void install_guard_handlers() noexcept {
    if (gGuardHandlersInstalled.exchange(true)) return;
    for (usize i = 0; i < kGuardSignalCount; ++i) {
        struct sigaction sa{};
        sa.sa_sigaction = &guard_signal;
        sa.sa_flags = SA_SIGINFO | SA_ONSTACK;
        sigemptyset(&sa.sa_mask);
        (void)sigaction(kGuardSignals[i], &sa, &gGuardPrevious[i]);
    }
}
#endif
}

void Backend::save_blocklist() noexcept {
    if (blocklistPath_.empty()) return;
    std::string out = export_split_identity();
    out += '\n';
    for (const auto& [key, e] : crashCounts_) {
        char line[128];
        std::snprintf(line, sizeof(line), "%016llx %u %s\n", static_cast<unsigned long long>(key), e.crashes,
                      e.name.empty() ? "?" : e.name.c_str());
        out += line;
    }
    (void)fileio::write_atomic(blocklistPath_, out.data(), out.size());
}

void Backend::load_crash_guard() noexcept {
    std::lock_guard<std::mutex> lock(guardMutex_);
    if (guardFile_) { std::fclose(guardFile_); guardFile_ = nullptr; }
    // Recuperação de dispositivo reinicializa sem diretório de cache: fica o
    // estado (e os caminhos) da primeira inicialização deste processo.
    if (!config_.cacheDirectory || !*config_.cacheDirectory) {
        if (blocklistPath_.empty()) return;
    } else {
        blocklistPath_ = std::string(config_.cacheDirectory) + "/aurea_vk_blocklist.txt";
    }
    const std::string guardPath = blocklistPath_.substr(0, blocklistPath_.size() - std::strlen("blocklist.txt")) + "guard.txt";

    crashCounts_.clear();
    blockedKeys_.clear();
    const std::string id = export_split_identity();
    std::vector<u8> file;
    if (read_whole(blocklistPath_, file)) {
        const std::string text(file.begin(), file.end());
        const usize eol = text.find('\n');
        if (eol == std::string::npos || text.compare(0, eol, id) != 0) {
            // Outro driver (sistema atualizado) ou outra GPU: tudo de novo.
            std::remove(blocklistPath_.c_str());
        } else {
            usize pos = eol + 1;
            while (pos < text.size()) {
                const usize end = std::min(text.find('\n', pos), text.size());
                const std::string line = text.substr(pos, end - pos);
                pos = end + 1;
                unsigned long long key = 0;
                unsigned crashes = 0;
                char name[64]{};
                if (std::sscanf(line.c_str(), "%16llx %u %63s", &key, &crashes, name) >= 2 && key) {
                    crashCounts_[key] = BlockEntry{crashes, name};
                }
            }
        }
    }

    // O processo anterior morreu dentro do driver?
    bool changed = false;
    if (read_whole(guardPath, file) && file.size() >= kGuardRecordBytes) {
        const std::string text(file.begin(), file.end());
        unsigned long long key = 0;
        char name[64]{};
        const bool crashed = text[kGuardCrashFlag] == 'C';
        const bool inside = std::sscanf(text.c_str(), "%16llx %63s", &key, name) >= 1 && key;
        if (inside && !crashed) {
            AUREA_LOG_INFO("vulkan: o processo anterior terminou durante '%s' sem travar (morto pelo sistema); "
                           "nao conta", name[0] ? name : "?");
        } else if (inside) {
            BlockEntry& e = crashCounts_[key];
            ++e.crashes;
            if (name[0]) e.name = name;
            changed = true;
            AUREA_LOG_ERROR("vulkan: o processo anterior morreu dentro do driver em '%s' (%016llx), %u vez(es) "
                            "neste driver", e.name.c_str(), key, e.crashes);
        }
    }
    for (const auto& [key, e] : crashCounts_) {
        if (e.crashes >= kGuardCrashesToBlock) {
            blockedKeys_[key] = e.crashes;
            AUREA_LOG_WARN("vulkan: '%s' (%016llx) bloqueado neste driver (%u travamentos); sai em bypass",
                           e.name.c_str(), static_cast<unsigned long long>(key), e.crashes);
        }
    }
    if (changed) save_blocklist();

    guardFile_ = std::fopen(guardPath.c_str(), "wb");
    if (guardFile_) {
        char rec[kGuardRecordBytes];
        std::memset(rec, ' ', sizeof(rec));
        std::memcpy(rec, "0000000000000000", 16);
        rec[sizeof(rec) - 1] = '\n';
        (void)std::fwrite(rec, 1, sizeof(rec), guardFile_);
        (void)std::fflush(guardFile_);
#if defined(__ANDROID__)
        gGuardFd.store(fileno(guardFile_), std::memory_order_release);
        install_guard_handlers();
#endif
    }
}

void Backend::close_crash_guard() noexcept {
    std::lock_guard<std::mutex> lock(guardMutex_);
    if (!guardFile_) return;
#if defined(__ANDROID__)
    gGuardArmed.store(false, std::memory_order_release);
    gGuardFd.store(-1, std::memory_order_release);
#endif
    std::fclose(guardFile_);
    guardFile_ = nullptr;
}

void Backend::guard_begin(u64 key, const char* what) noexcept {
    if (!key) return;
    std::lock_guard<std::mutex> lock(guardMutex_);
    if (!guardFile_) return;
    char rec[kGuardRecordBytes];
    std::memset(rec, ' ', sizeof(rec));
    char name[40]{};
    usize n = 0;
    // Nome sem espaços (o leitor usa %s): o resto vira '_'.
    for (const char* s = what && *what ? what : "?"; *s && n + 1 < sizeof(name); ++s)
        name[n++] = (*s == ' ' || *s == '\n' || *s == '\t') ? '_' : *s;
    const int len = std::snprintf(rec, sizeof(rec), "%016llx %s", static_cast<unsigned long long>(key), name);
    if (len > 0 && static_cast<usize>(len) < sizeof(rec)) rec[len] = ' ';
    rec[sizeof(rec) - 1] = '\n';
    std::rewind(guardFile_);
    (void)std::fwrite(rec, 1, sizeof(rec), guardFile_);
    (void)std::fflush(guardFile_);
#if defined(__ANDROID__)
    gGuardArmed.store(true, std::memory_order_release);
#endif
}

void Backend::guard_end() noexcept {
    std::lock_guard<std::mutex> lock(guardMutex_);
    if (!guardFile_) return;
    char rec[kGuardRecordBytes];
    std::memset(rec, ' ', sizeof(rec));
#if defined(__ANDROID__)
    gGuardArmed.store(false, std::memory_order_release);
#endif
    std::memcpy(rec, "0000000000000000", 16);
    rec[sizeof(rec) - 1] = '\n';
    std::rewind(guardFile_);
    (void)std::fwrite(rec, 1, sizeof(rec), guardFile_);
    (void)std::fflush(guardFile_);
}

void Backend::set_export_pass_split(bool split, u32 passes) noexcept {
    const u32 want = split ? std::max(1u, passes) : 0u;
    if (want == passesPerCommandBuffer_) return;
    if (split) AUREA_LOG_INFO("vulkan: export com %u passe(s) por envio", want);
    else AUREA_LOG_INFO("vulkan: export com o quadro inteiro num envio");
    passesPerCommandBuffer_ = want;
}

// =============================================================================
// Ciclo de vida
// =============================================================================
Status Backend::initialize(const BackendConfig& config) noexcept {
    if (initialized_) return OkStatus;
    config_ = config;
    framesInFlight_ = std::clamp<u32>(config.framesInFlight, 1, 3);
    deviceLost_ = false;
    recordingStatus_ = OkStatus;

#if defined(_WIN32) && defined(AUREA_VK_HOST_PRESENT)
    // Aurea PC: placa sem Vulkan (driver velho, PC antigo, máquina virtual) ou
    // programa de terceiros com uma camada quebrada não impedem o app de abrir.
    // 1º normal; 2º sem as camadas de terceiros; 3º Vulkan por software.
    // AUREA_VK_SOFTWARE=1 vai direto ao terceiro (diagnóstico).
    char force[4]{};
    const bool software = GetEnvironmentVariableA("AUREA_VK_SOFTWARE", force, sizeof(force)) && force[0] == '1';
    const auto start = [&]() -> Status {
        physical_ = VK_NULL_HANDLE;
        hasSurfaceExt_ = false;
        if (const Status s = create_instance(config.enableValidation); !s.ok()) return s;
        if (const Status s = pick_device(); !s.ok()) return s;
        return create_device();
    };
    Status started{Errc::NotSupported, "biblioteca Vulkan ausente"};
    if (!software && load_library()) {
        started = start();
        if (!started.ok()) {
            AUREA_LOG_WARN("vulkan: tentando sem camadas de terceiros");
            shutdown();
            SetEnvironmentVariableA("VK_LOADER_LAYERS_DISABLE", "~implicit~");
            started = start();
        }
    }
    if (!started.ok()) {
        AUREA_LOG_WARN("vulkan: tentando o Vulkan por software");
        shutdown();
        if (load_software_library()) started = start();
    }
    if (!started.ok()) { shutdown(); return started; }
#else
    if (!load_library()) return Status{Errc::NotSupported, "biblioteca Vulkan ausente"};
    if (const Status s = create_instance(config.enableValidation); !s.ok()) return s;
#if defined(__ANDROID__)
    if (config.enableValidation) {
        char startupProbe[PROP_VALUE_MAX]{};
        __system_property_get("debug.aurea.gpu", startupProbe);
        if (std::strcmp(startupProbe, "reject-vulkan") == 0)
            return Status{Errc::NotSupported, "diagnostic: Vulkan device rejected after instance creation"};
    }
#endif
    if (const Status s = pick_device(); !s.ok()) return s;
    if (const Status s = create_device(); !s.ok()) return s;
#endif

    allocator_.initialize(physical_, device_, instanceFunctions_, deviceFunctions_);
    fill_capabilities();
    load_pipeline_cache();
    {
        // A recuperação de dispositivo reinicializa sem diretório de cache:
        // fica o caminho da primeira inicialização.
        if (std::string marker = export_split_marker_path(); !marker.empty()) splitMarkerPath_ = std::move(marker);
        u32 split = gExportSplitAfterLoss.load(std::memory_order_acquire);
        if (!split && !splitMarkerPath_.empty()) {
            std::vector<u8> file;
            if (read_whole(splitMarkerPath_, file)) {
                const std::string id = export_split_identity();
                const bool same = file.size() >= id.size() && std::memcmp(file.data(), id.data(), id.size()) == 0;
                if (same) {
                    // 1.1.4 (P1-13): o número depois da identidade; o arquivo
                    // antigo (sem número, perda de antes da 1.1.4) vale 8.
                    u32 passes = 0;
                    for (usize i = id.size(); i < file.size() && file[i] >= '0' && file[i] <= '9' && passes < 1000; ++i)
                        passes = passes * 10 + static_cast<u32>(file[i] - '0');
                    split = passes == 1 ? 1u : 8u;
                } else {
                    // Outro driver (sistema atualizado) ou outra GPU: mede de novo.
                    std::remove(splitMarkerPath_.c_str());
                }
            }
        }
        passesPerCommandBuffer_ = split;
        if (split) AUREA_LOG_INFO("vulkan: export em %u passe(s) por envio (dispositivo perdido antes neste aparelho)", split);
    }
    load_crash_guard();
#if defined(__ANDROID__)
    // Três pipelines diferentes já derrubaram este driver: ele não é confiável
    // para o motor. Recusar aqui faz a JNI subir o OpenGL ES 3.1 (aurea_jni.cpp)
    // em vez de o app morrer a cada abertura. No PC não há reserva: segue.
    if (blockedKeys_.size() >= 3) {
        AUREA_LOG_ERROR("vulkan: %u pipelines travaram este driver; usando a reserva OpenGL ES",
                        static_cast<u32>(blockedKeys_.size()));
        return Status{Errc::NotSupported, "driver Vulkan instavel neste aparelho (travou em varios pipelines)"};
    }
#endif

    if (const Status s = create_frames(); !s.ok()) return s;
    if (const Status s = create_dummies(); !s.ok()) return s;

    initialized_ = true;
    AUREA_LOG_INFO("vulkan: %s", caps_.summary().c_str());
    return OkStatus;
}

void Backend::shutdown() noexcept {
    close_crash_guard();
    if (!device_ && !instance_) return;
    if (device_) deviceFunctions_.vkDeviceWaitIdle(device_);
    if (device_ && recoveryFence_) deviceFunctions_.vkDestroyFence(device_, recoveryFence_, nullptr);
    recoveryFence_ = VK_NULL_HANDLE;
    if (device_) collect_immediate(true);

#if defined(AUREA_VK_HOST_PRESENT)
    // Antes da fila adiada: as imagens do anel saem por ela.
    detach_host_present();
#endif
    for (u32 i = 0; i < 3; ++i) run_deferred(frames_[i]);
    destroy_swapchain();
    if (surface_) {
        instanceFunctions_.vkDestroySurfaceKHR(instance_, surface_, nullptr);
        surface_ = VK_NULL_HANDLE;
    }

    if (device_) {
        save_pipeline_cache();
        textures_.for_each([this](u64, Texture& t) { destroy_texture_now(t); });
        textures_.clear();
        buffers_.for_each([this](u64, Buffer& b) { destroy_buffer_now(b); });
        buffers_.clear();
        // Compartilhados: vários handles, um objeto — destruído uma vez, pelo cache.
        pipelines_.for_each([this](u64, PipelineObject& p) {
            if (!p.sharedKey) deviceFunctions_.vkDestroyPipeline(device_, p.pipeline, nullptr);
        });
        pipelines_.clear();
        for (auto& [k, p] : sharedPipelines_) deviceFunctions_.vkDestroyPipeline(device_, p.pipeline, nullptr);
        sharedPipelines_.clear();
        shaders_.for_each([this](u64, ShaderModule& s) {
            if (!s.sharedKey) deviceFunctions_.vkDestroyShaderModule(device_, s.module, nullptr);
        });
        shaders_.clear();
        for (auto& [k, s] : sharedShaders_) deviceFunctions_.vkDestroyShaderModule(device_, s.module, nullptr);
        sharedShaders_.clear();
        samplers_.for_each([this](u64, SamplerObject& s) {
            deviceFunctions_.vkDestroySampler(device_, s.sampler, nullptr);
            if (s.conversion) deviceFunctions_.vkDestroySamplerYcbcrConversion(device_, s.conversion, nullptr);
        });
        samplers_.clear();
        for (auto& [k, rp] : renderPasses_) deviceFunctions_.vkDestroyRenderPass(device_, rp, nullptr);
        renderPasses_.clear();
        for (Framebuffer3d& f : framebuffers3d_) if (f.fb) deviceFunctions_.vkDestroyFramebuffer(device_, f.fb, nullptr);
        framebuffers3d_.clear();
        for (auto& [k, rp] : renderPasses3d_) deviceFunctions_.vkDestroyRenderPass(device_, rp, nullptr);
        renderPasses3d_.clear();
        for (auto& [k, l] : layouts_) deviceFunctions_.vkDestroyPipelineLayout(device_, l, nullptr);
        layouts_.clear();
        for (auto& [k, l] : setLayouts_) deviceFunctions_.vkDestroyDescriptorSetLayout(device_, l, nullptr);
        setLayouts_.clear();
        ycbcrByFormat_.clear();
        importedByBuffer_.clear();
        if (defaultSampler_) deviceFunctions_.vkDestroySampler(device_, defaultSampler_, nullptr);
        defaultSampler_ = VK_NULL_HANDLE;
        destroy_frames();
        if (pipelineCache_) deviceFunctions_.vkDestroyPipelineCache(device_, pipelineCache_, nullptr);
        pipelineCache_ = VK_NULL_HANDLE;
        allocator_.shutdown();
        deviceFunctions_.vkDestroyDevice(device_, nullptr);
        device_ = VK_NULL_HANDLE;
    }
    if (messenger_) {
        instanceFunctions_.vkDestroyDebugUtilsMessengerEXT(instance_, messenger_, nullptr);
        messenger_ = VK_NULL_HANDLE;
    }
    if (instance_) {
        instanceFunctions_.vkDestroyInstance(instance_, nullptr);
        instance_ = VK_NULL_HANDLE;
    }
    current_ = lastSubmitted_ = nullptr;
    initialized_ = false;
}

// =============================================================================
// Instância
// =============================================================================
Status Backend::create_instance(bool validation) noexcept {
    u32 version = VK_API_VERSION_1_0;
    if (vkEnumerateInstanceVersion) vkEnumerateInstanceVersion(&version);
    // Vulkan 1.0 continua renderizando e decodificando via planos YUV.
    // Zero-copy é uma capacidade opcional, não um requisito para abrir o app.
    instanceApiVersion_ = config_.conservativeVulkan ? VK_API_VERSION_1_0
        : std::min(version, u32{VK_API_VERSION_1_1});

    u32 count = 0;
    vkEnumerateInstanceExtensionProperties(nullptr, &count, nullptr);
    std::vector<VkExtensionProperties> exts(count);
    vkEnumerateInstanceExtensionProperties(nullptr, &count, exts.data());

    std::vector<const char*> enabled;
    if (has_extension(exts, VK_KHR_SURFACE_EXTENSION_NAME)) {
#if defined(VK_USE_PLATFORM_ANDROID_KHR)
        if (has_extension(exts, VK_KHR_ANDROID_SURFACE_EXTENSION_NAME)) {
            enabled.push_back(VK_KHR_SURFACE_EXTENSION_NAME);
            enabled.push_back(VK_KHR_ANDROID_SURFACE_EXTENSION_NAME);
            hasSurfaceExt_ = true;
        }
#elif defined(VK_USE_PLATFORM_WIN32_KHR)
        if (has_extension(exts, VK_KHR_WIN32_SURFACE_EXTENSION_NAME)) {
            enabled.push_back(VK_KHR_SURFACE_EXTENSION_NAME);
            enabled.push_back(VK_KHR_WIN32_SURFACE_EXTENSION_NAME);
            hasSurfaceExt_ = true;
        }
#endif
    }
    debugUtils_ = has_extension(exts, VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
    if (debugUtils_) enabled.push_back(VK_EXT_DEBUG_UTILS_EXTENSION_NAME);

    std::vector<const char*> layers;
    if (validation) {
        u32 lc = 0;
        vkEnumerateInstanceLayerProperties(&lc, nullptr);
        std::vector<VkLayerProperties> props(lc);
        vkEnumerateInstanceLayerProperties(&lc, props.data());
        bool found = false;
        for (const VkLayerProperties& l : props) {
            if (std::strcmp(l.layerName, "VK_LAYER_KHRONOS_validation") == 0) found = true;
        }
        if (found) {
            layers.push_back("VK_LAYER_KHRONOS_validation");
            caps_.validationEnabled = true;
        } else {
            AUREA_LOG_WARN("vulkan: camada de validacao pedida mas nao instalada");
        }
    }

    VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
    app.pApplicationName = "Aurea Editor";
    app.applicationVersion = VK_MAKE_VERSION(2, 0, 0);
    app.pEngineName = "Aurea Engine";
    app.engineVersion = VK_MAKE_VERSION(2, 0, 0);
    app.apiVersion = instanceApiVersion_;

    VkInstanceCreateInfo info{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    info.pApplicationInfo = &app;
    info.enabledExtensionCount = static_cast<u32>(enabled.size());
    info.ppEnabledExtensionNames = enabled.data();
    info.enabledLayerCount = static_cast<u32>(layers.size());
    info.ppEnabledLayerNames = layers.data();
    if (const Status s = check(vkCreateInstance(&info, nullptr, &instance_), "vkCreateInstance"); !s.ok()) return s;
    load_instance(instance_, instanceFunctions_);

    if (debugUtils_ && caps_.validationEnabled && instanceFunctions_.vkCreateDebugUtilsMessengerEXT) {
        VkDebugUtilsMessengerCreateInfoEXT m{VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT};
        m.messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT;
        m.messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT
                      | VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT;
        m.pfnUserCallback = &debug_callback;
        (void)instanceFunctions_.vkCreateDebugUtilsMessengerEXT(instance_, &m, nullptr, &messenger_);
    }
    return OkStatus;
}

// =============================================================================
// Dispositivo
// =============================================================================
Status Backend::pick_device() noexcept {
    u32 count = 0;
    instanceFunctions_.vkEnumeratePhysicalDevices(instance_, &count, nullptr);
    if (count == 0) return Status{Errc::NotSupported, "nenhuma GPU Vulkan"};
    std::vector<VkPhysicalDevice> devices(count);
    instanceFunctions_.vkEnumeratePhysicalDevices(instance_, &count, devices.data());

    // Preferência: discreta > integrada > outras, sempre com fila gráfica+compute
    // e Vulkan 1.0+. No celular só há uma; no host de testes, pega a dedicada.
    i32 bestScore = -1;
    for (VkPhysicalDevice d : devices) {
        VkPhysicalDeviceProperties p{};
        instanceFunctions_.vkGetPhysicalDeviceProperties(d, &p);
        if (p.apiVersion < VK_API_VERSION_1_0) continue;
        u32 qc = 0;
        instanceFunctions_.vkGetPhysicalDeviceQueueFamilyProperties(d, &qc, nullptr);
        std::vector<VkQueueFamilyProperties> qs(qc);
        instanceFunctions_.vkGetPhysicalDeviceQueueFamilyProperties(d, &qc, qs.data());
        u32 family = kInvalidIndex;
        for (u32 i = 0; i < qc; ++i) {
            if ((qs[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) && (qs[i].queueFlags & VK_QUEUE_COMPUTE_BIT)) {
                family = i;
                break;
            }
        }
        if (family == kInvalidIndex) continue;
        i32 score = 1;
        if (p.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU) score = 4;
        else if (p.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU) score = 3;
        else if (p.deviceType == VK_PHYSICAL_DEVICE_TYPE_VIRTUAL_GPU) score = 2;
        if (score > bestScore) {
            bestScore = score;
            physical_ = d;
            graphicsFamily_ = family;
            apiVersion_ = std::min(p.apiVersion, instanceApiVersion_);
        }
    }
    if (!physical_) return Status{Errc::NotSupported, "nenhuma GPU Vulkan com fila grafica e compute"};
    return OkStatus;
}

Status Backend::create_device() noexcept {
    u32 count = 0;
    instanceFunctions_.vkEnumerateDeviceExtensionProperties(physical_, nullptr, &count, nullptr);
    std::vector<VkExtensionProperties> exts(count);
    instanceFunctions_.vkEnumerateDeviceExtensionProperties(physical_, nullptr, &count, exts.data());

    std::vector<const char*> enabled;
    if (hasSurfaceExt_ && has_extension(exts, VK_KHR_SWAPCHAIN_EXTENSION_NAME)) {
        enabled.push_back(VK_KHR_SWAPCHAIN_EXTENSION_NAME);
    }
#if defined(VK_USE_PLATFORM_ANDROID_KHR)
    // Zero-copy: o AHardwareBuffer do MediaCodec vira VkImage. Precisa das
    // duas extensões — memória externa de AHB e posse vinda de fila
    // estrangeira (o decoder não é uma fila Vulkan).
    if (apiVersion_ >= VK_API_VERSION_1_1 &&
        has_extension(exts, VK_ANDROID_EXTERNAL_MEMORY_ANDROID_HARDWARE_BUFFER_EXTENSION_NAME) &&
        has_extension(exts, VK_EXT_QUEUE_FAMILY_FOREIGN_EXTENSION_NAME)) {
        enabled.push_back(VK_ANDROID_EXTERNAL_MEMORY_ANDROID_HARDWARE_BUFFER_EXTENSION_NAME);
        hasAhb_ = true;
        if (has_extension(exts, VK_EXT_QUEUE_FAMILY_FOREIGN_EXTENSION_NAME)) {
            enabled.push_back(VK_EXT_QUEUE_FAMILY_FOREIGN_EXTENSION_NAME);
            hasForeignQueue_ = true;
        }
    }
#endif
    // MSAA do 3D: profundidade de 1 amostra resolvida no próprio passe (a
    // amostra 0), para SSAO/sombra de contato lerem sem pré-passe. As duas
    // extensões dependem de multiview/maintenance2, que são núcleo no 1.1.
    depthResolve_ = false;
    if (apiVersion_ >= VK_API_VERSION_1_1 && !config_.conservativeVulkan
        && has_extension(exts, VK_KHR_CREATE_RENDERPASS_2_EXTENSION_NAME)
        && has_extension(exts, VK_KHR_DEPTH_STENCIL_RESOLVE_EXTENSION_NAME)) {
        enabled.push_back(VK_KHR_CREATE_RENDERPASS_2_EXTENSION_NAME);
        enabled.push_back(VK_KHR_DEPTH_STENCIL_RESOLVE_EXTENSION_NAME);
        depthResolve_ = true;
    }

    VkPhysicalDeviceSamplerYcbcrConversionFeatures ycbcr{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SAMPLER_YCBCR_CONVERSION_FEATURES};
    VkPhysicalDeviceFeatures2 features2{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
    if (apiVersion_ >= VK_API_VERSION_1_1 && instanceFunctions_.vkGetPhysicalDeviceFeatures2) {
        features2.pNext = &ycbcr;
        instanceFunctions_.vkGetPhysicalDeviceFeatures2(physical_, &features2);
    } else {
        instanceFunctions_.vkGetPhysicalDeviceFeatures(physical_, &features2.features);
    }
    hasYcbcr_ = ycbcr.samplerYcbcrConversion == VK_TRUE;
#if !defined(__ANDROID__)
    // PC: float16 em shader (VK_KHR_shader_float16_int8; a instância fica no
    // 1.1, então é a extensão e não o núcleo 1.2) e armazenamento de 16 bits.
    // Sem consultar, toda placa de mesa saía "fp16 nao" e caía para MID. O
    // Android segue como estava (recurso desligado e caps falsas).
    fp16Shader_ = storage16_ = false;
    VkPhysicalDeviceShaderFloat16Int8FeaturesKHR f16{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_FLOAT16_INT8_FEATURES_KHR};
    VkPhysicalDevice16BitStorageFeatures s16{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_16BIT_STORAGE_FEATURES};
    if (apiVersion_ >= VK_API_VERSION_1_1 && instanceFunctions_.vkGetPhysicalDeviceFeatures2) {
        const bool hasF16 = has_extension(exts, VK_KHR_SHADER_FLOAT16_INT8_EXTENSION_NAME);
        VkPhysicalDeviceFeatures2 q{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
        q.pNext = &s16;
        if (hasF16) s16.pNext = &f16;
        instanceFunctions_.vkGetPhysicalDeviceFeatures2(physical_, &q);
        s16.pNext = nullptr;
        fp16Shader_ = hasF16 && f16.shaderFloat16 == VK_TRUE;
        storage16_ = s16.storageBuffer16BitAccess == VK_TRUE;
        if (fp16Shader_) enabled.push_back(VK_KHR_SHADER_FLOAT16_INT8_EXTENSION_NAME);
    }
#endif

    VkPhysicalDeviceSamplerYcbcrConversionFeatures ycbcrEnable{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SAMPLER_YCBCR_CONVERSION_FEATURES};
    ycbcrEnable.samplerYcbcrConversion = hasYcbcr_ ? VK_TRUE : VK_FALSE;
    VkPhysicalDeviceFeatures2 enable{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
    enable.pNext = &ycbcrEnable;
#if !defined(__ANDROID__)
    VkPhysicalDeviceShaderFloat16Int8FeaturesKHR f16Enable{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_FLOAT16_INT8_FEATURES_KHR};
    VkPhysicalDevice16BitStorageFeatures s16Enable{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_16BIT_STORAGE_FEATURES};
    f16Enable.shaderFloat16 = fp16Shader_ ? VK_TRUE : VK_FALSE;
    s16Enable.storageBuffer16BitAccess = storage16_ ? VK_TRUE : VK_FALSE;
    if (storage16_) { s16Enable.pNext = enable.pNext; enable.pNext = &s16Enable; }
    if (fp16Shader_) { f16Enable.pNext = enable.pNext; enable.pNext = &f16Enable; }
#endif
    // Só o que o motor usa. Ligar recurso "por via das dúvidas" custa em alguns
    // drivers móveis (e alguns recusam o dispositivo inteiro).
    enable.features.samplerAnisotropy = features2.features.samplerAnisotropy;
    enable.features.fragmentStoresAndAtomics = features2.features.fragmentStoresAndAtomics;
    // Texturas comprimidas (KTX2/Basis transcodificado para o formato nativo).
    enable.features.textureCompressionASTC_LDR = features2.features.textureCompressionASTC_LDR;
    enable.features.textureCompressionETC2 = features2.features.textureCompressionETC2;
    enable.features.textureCompressionBC = features2.features.textureCompressionBC;
    // Recorte MASK por cobertura (MSAA): sem alpha-to-one o alfa guardado
    // seria a cobertura, e não 1.
    enable.features.alphaToOne = features2.features.alphaToOne;
    alphaToOne_ = features2.features.alphaToOne == VK_TRUE;

    const float priority = 1.0f;
    VkDeviceQueueCreateInfo q{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
    q.queueFamilyIndex = graphicsFamily_;
    q.queueCount = 1;
    q.pQueuePriorities = &priority;
    // 1.2.6 ("deixem o app mais leve"): metade dos travamentos de tela da 1.2.5
    // tinha a interface parada em `queueBuffer`, à espera de um quadro nosso na
    // GPU. Com prioridade baixa, os botões e a timeline passam na frente da
    // prévia; com a interface parada, o motor segue com a GPU inteira.
    VkDeviceQueueGlobalPriorityCreateInfoEXT behindInterface{VK_STRUCTURE_TYPE_DEVICE_QUEUE_GLOBAL_PRIORITY_CREATE_INFO_EXT};
    behindInterface.globalPriority = VK_QUEUE_GLOBAL_PRIORITY_LOW_EXT;
    const char* priorityExtension = has_extension(exts, "VK_KHR_global_priority") ? "VK_KHR_global_priority"
                                  : has_extension(exts, "VK_EXT_global_priority") ? "VK_EXT_global_priority" : nullptr;
#if defined(__ANDROID__)
    if (config_.conservativeVulkan) priorityExtension = nullptr;
#else
    if (!std::getenv("AUREA_GPU_LOW_PRIORITY")) priorityExtension = nullptr;   // no PC, só para o teste
#endif
    if (priorityExtension) {
        enabled.push_back(priorityExtension);
        q.pNext = &behindInterface;
    }

    hasMemoryBudget_ = apiVersion_ >= VK_API_VERSION_1_1
        && instanceFunctions_.vkGetPhysicalDeviceMemoryProperties2
        && has_extension(exts, VK_EXT_MEMORY_BUDGET_EXTENSION_NAME);
    if (hasMemoryBudget_) enabled.push_back(VK_EXT_MEMORY_BUDGET_EXTENSION_NAME);

    VkDeviceCreateInfo info{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
    info.pNext = apiVersion_ >= VK_API_VERSION_1_1 ? &enable : nullptr;
    info.pEnabledFeatures = info.pNext ? nullptr : &enable.features;
    info.queueCreateInfoCount = 1;
    info.pQueueCreateInfos = &q;
    info.enabledExtensionCount = static_cast<u32>(enabled.size());
    info.ppEnabledExtensionNames = enabled.data();
    VkResult created = instanceFunctions_.vkCreateDevice(physical_, &info, nullptr, &device_);
    if (created != VK_SUCCESS && priorityExtension) {
        AUREA_LOG_WARN("Vulkan: tentando dispositivo sem prioridade baixa de fila");
        enabled.erase(std::remove(enabled.begin(), enabled.end(), priorityExtension), enabled.end());
        priorityExtension = nullptr;
        q.pNext = nullptr;
        info.enabledExtensionCount = static_cast<u32>(enabled.size());
        info.ppEnabledExtensionNames = enabled.data();
        device_ = VK_NULL_HANDLE;
        created = instanceFunctions_.vkCreateDevice(physical_, &info, nullptr, &device_);
    }
    AUREA_LOG_INFO("Vulkan: fila com prioridade %s", priorityExtension ? "baixa (interface na frente)" : "normal");
    if (hasMemoryBudget_ && (created == VK_ERROR_EXTENSION_NOT_PRESENT
        || created == VK_ERROR_FEATURE_NOT_PRESENT || created == VK_ERROR_INITIALIZATION_FAILED)) {
        AUREA_LOG_WARN("Vulkan: tentando dispositivo sem VK_EXT_memory_budget");
        enabled.erase(std::remove_if(enabled.begin(), enabled.end(), [](const char* name) {
            return std::strcmp(name, VK_EXT_MEMORY_BUDGET_EXTENSION_NAME) == 0;
        }), enabled.end());
        hasMemoryBudget_ = false;
        info.enabledExtensionCount = static_cast<u32>(enabled.size());
        info.ppEnabledExtensionNames = enabled.data();
        device_ = VK_NULL_HANDLE;
        created = instanceFunctions_.vkCreateDevice(physical_, &info, nullptr, &device_);
    }
    if (created != VK_SUCCESS && (hasAhb_ || hasYcbcr_)) {
        // Some mobile drivers advertise external video features but reject
        // device creation with them. Keep Vulkan and use the YUV upload path.
        AUREA_LOG_WARN("Vulkan: tentando dispositivo sem extensoes de video");
        enabled.erase(std::remove_if(enabled.begin(), enabled.end(), [](const char* e) {
            return std::strcmp(e, "VK_ANDROID_external_memory_android_hardware_buffer") == 0
                || std::strcmp(e, "VK_EXT_queue_family_foreign") == 0;
        }), enabled.end());
        hasAhb_ = hasForeignQueue_ = hasYcbcr_ = false;
#if !defined(__ANDROID__)
        // Sem a cadeia de recursos: fp16 também não fica ligado.
        enabled.erase(std::remove_if(enabled.begin(), enabled.end(), [](const char* e) {
            return std::strcmp(e, VK_KHR_SHADER_FLOAT16_INT8_EXTENSION_NAME) == 0;
        }), enabled.end());
        fp16Shader_ = storage16_ = false;
#endif
        info.pNext = nullptr;
        info.pEnabledFeatures = &enable.features;
        info.enabledExtensionCount = static_cast<u32>(enabled.size());
        info.ppEnabledExtensionNames = enabled.data();
        device_ = VK_NULL_HANDLE;
        created = instanceFunctions_.vkCreateDevice(physical_, &info, nullptr, &device_);
    }
    if (created != VK_SUCCESS && (depthResolve_ || alphaToOne_)) {
        // Extras do MSAA do 3D são opcionais: o 3D continua (sem profundidade
        // resolvida e com o recorte por descarte) num driver que os recuse.
        AUREA_LOG_WARN("Vulkan: tentando dispositivo sem resolve de profundidade/alpha-to-one");
        enabled.erase(std::remove_if(enabled.begin(), enabled.end(), [](const char* e) {
            return std::strcmp(e, VK_KHR_CREATE_RENDERPASS_2_EXTENSION_NAME) == 0
                || std::strcmp(e, VK_KHR_DEPTH_STENCIL_RESOLVE_EXTENSION_NAME) == 0;
        }), enabled.end());
        depthResolve_ = alphaToOne_ = false;
        enable.features.alphaToOne = VK_FALSE;
        info.enabledExtensionCount = static_cast<u32>(enabled.size());
        info.ppEnabledExtensionNames = enabled.data();
        device_ = VK_NULL_HANDLE;
        created = instanceFunctions_.vkCreateDevice(physical_, &info, nullptr, &device_);
    }
    if (const Status s = check(created, "vkCreateDevice"); !s.ok()) return s;
    load_device(instanceFunctions_, device_, deviceFunctions_);
    if (depthResolve_ && !deviceFunctions_.vkCreateRenderPass2KHR) depthResolve_ = false;
    deviceFunctions_.vkGetDeviceQueue(device_, graphicsFamily_, 0, &queue_);

    caps_.extensions.clear();
    for (const char* e : enabled) caps_.extensions.emplace_back(e);
    return OkStatus;
}

void Backend::fill_capabilities() noexcept {
    VkPhysicalDeviceProperties p{};
    instanceFunctions_.vkGetPhysicalDeviceProperties(physical_, &p);
    VkPhysicalDeviceFeatures f{};
    instanceFunctions_.vkGetPhysicalDeviceFeatures(physical_, &f);

    VkPhysicalDevice16BitStorageFeatures s16{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_16BIT_STORAGE_FEATURES};
    VkPhysicalDeviceFeatures2 f2{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
    // Do not chain Vulkan 1.2 feature structs into a 1.0/1.1 driver.
    if (apiVersion_ >= VK_API_VERSION_1_1 && instanceFunctions_.vkGetPhysicalDeviceFeatures2) {
        f2.pNext = &s16;
        instanceFunctions_.vkGetPhysicalDeviceFeatures2(physical_, &f2);
    }

    caps_.apiName = "Vulkan";
    caps_.apiMajor = VK_VERSION_MAJOR(p.apiVersion);
    caps_.apiMinor = VK_VERSION_MINOR(p.apiVersion);
    caps_.apiPatch = VK_VERSION_PATCH(p.apiVersion);
    caps_.deviceName = p.deviceName;
    char drv[64];
    std::snprintf(drv, sizeof(drv), "driver 0x%08x", p.driverVersion);
    caps_.driverInfo = drv;
    caps_.vendorId = p.vendorID;
    caps_.deviceId = p.deviceID;
    caps_.boundedPipelinePrewarm = p.vendorID == 0x13B5u;   // ARM (Mali)
    switch (p.deviceType) {
        case VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU: caps_.deviceType = GpuDeviceType::Integrated; break;
        case VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU:   caps_.deviceType = GpuDeviceType::Discrete; break;
        case VK_PHYSICAL_DEVICE_TYPE_VIRTUAL_GPU:    caps_.deviceType = GpuDeviceType::Virtual; break;
        case VK_PHYSICAL_DEVICE_TYPE_CPU:            caps_.deviceType = GpuDeviceType::Cpu; break;
        default: break;
    }
#if !defined(__ANDROID__)
    // PC: o que ficou ligado no dispositivo (create_device).
    caps_.fp16Arithmetic = fp16Shader_;
    caps_.fp16Storage = storage16_;
#else
    caps_.fp16Arithmetic = false; // shaderFloat16 não foi habilitado no dispositivo
    caps_.fp16Storage = s16.storageBuffer16BitAccess == VK_TRUE;
#endif
    caps_.int16Arithmetic = f.shaderInt16 == VK_TRUE;

    const VkPhysicalDeviceLimits& l = p.limits;
    caps_.maxTexture2D = l.maxImageDimension2D;
    caps_.maxComputeWorkGroupInvocations = l.maxComputeWorkGroupInvocations;
    for (int i = 0; i < 3; ++i) caps_.maxComputeWorkGroupSize[i] = l.maxComputeWorkGroupSize[i];
    caps_.maxComputeSharedMemoryBytes = l.maxComputeSharedMemorySize;
    for (int i = 0; i < 3; ++i) caps_.maxComputeWorkGroupCount[i] = l.maxComputeWorkGroupCount[i];
    caps_.maxStorageBufferRange = l.maxStorageBufferRange;
    const u32 storageBuffers = std::min(l.maxPerStageDescriptorStorageBuffers, l.maxDescriptorSetStorageBuffers);
    caps_.maxComputeStorageBuffers = storageBuffers;
    caps_.maxFragmentStorageBuffers = storageBuffers;
    caps_.maxPushConstantBytes = l.maxPushConstantsSize;
    caps_.maxUniformBufferRange = l.maxUniformBufferRange;
    caps_.maxBoundDescriptorSets = l.maxBoundDescriptorSets;
    caps_.maxPerStageSampledImages = l.maxPerStageDescriptorSampledImages;
    caps_.maxPerStageStorageImages = l.maxPerStageDescriptorStorageImages;
    caps_.maxColorAttachments = l.maxColorAttachments;
    caps_.minUniformBufferOffsetAlignment = static_cast<u32>(std::max<VkDeviceSize>(16, l.minUniformBufferOffsetAlignment));
    // A framebuffer limit is the union of supported formats. 3D specifically
    // uses RGBA16F and D32F transient attachments for multisampling.
    const auto attachment_samples = [&](VkFormat format, VkImageUsageFlags usage) {
        VkImageFormatProperties props{};
        const VkResult result = instanceFunctions_.vkGetPhysicalDeviceImageFormatProperties(
            physical_, format, VK_IMAGE_TYPE_2D, VK_IMAGE_TILING_OPTIMAL,
            usage | VK_IMAGE_USAGE_TRANSIENT_ATTACHMENT_BIT, 0, &props);
        return result == VK_SUCCESS ? static_cast<u32>(props.sampleCounts) : 0u;
    };
    caps_.colorSampleCountMask = 1u | (l.framebufferColorSampleCounts
        & attachment_samples(VK_FORMAT_R16G16B16A16_SFLOAT, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT));
    caps_.depthSampleCountMask = 1u | (l.framebufferDepthSampleCounts
        & attachment_samples(VK_FORMAT_D32_SFLOAT, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT));
    caps_.depthResolveSampleZero = depthResolve_;
    caps_.alphaToOne = alphaToOne_;

    // Timestamps: a fila precisa ter bits válidos e o período ser conhecido.
    u32 qc = 0;
    instanceFunctions_.vkGetPhysicalDeviceQueueFamilyProperties(physical_, &qc, nullptr);
    std::vector<VkQueueFamilyProperties> qs(qc);
    instanceFunctions_.vkGetPhysicalDeviceQueueFamilyProperties(physical_, &qc, qs.data());
    const u32 validBits = graphicsFamily_ < qc ? qs[graphicsFamily_].timestampValidBits : 0;
    caps_.timestampQueries = validBits > 0 && l.timestampPeriod > 0.0f
                          && (l.timestampComputeAndGraphics == VK_TRUE || validBits > 0);
    caps_.timestampPeriodNs = l.timestampPeriod;
    timestampPeriod_ = l.timestampPeriod;
    timestampMask_ = validBits >= 64 ? ~0ull : ((1ull << validBits) - 1ull);
    timersEnabled_ = caps_.timestampQueries && config_.enableGpuTimers;

    auto fmt = [&](VkFormat vf, VkFormatFeatureFlags want) {
        VkFormatProperties fp{};
        instanceFunctions_.vkGetPhysicalDeviceFormatProperties(physical_, vf, &fp);
        return (fp.optimalTilingFeatures & want) == want;
    };
    caps_.rgba16fRenderable = fmt(VK_FORMAT_R16G16B16A16_SFLOAT, VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT);
    caps_.rgba16fFilterable = fmt(VK_FORMAT_R16G16B16A16_SFLOAT, VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT);
    caps_.rgba16fStorage = fmt(VK_FORMAT_R16G16B16A16_SFLOAT, VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT);
    caps_.r16UnormSampled = fmt(VK_FORMAT_R16_UNORM, VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT);
    caps_.maxSamplerAnisotropy = f.samplerAnisotropy ? std::max(1.0f, l.maxSamplerAnisotropy) : 1.0f;
    caps_.depth32fAttachment = fmt(VK_FORMAT_D32_SFLOAT, VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT);
    caps_.depth24Attachment = fmt(VK_FORMAT_X8_D24_UNORM_PACK32, VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT);
    caps_.depth32fSampled = fmt(VK_FORMAT_D32_SFLOAT, VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT);
    caps_.textureCompressionASTC = f.textureCompressionASTC_LDR == VK_TRUE;
    caps_.textureCompressionETC2 = f.textureCompressionETC2 == VK_TRUE;
    caps_.textureCompressionBC = f.textureCompressionBC == VK_TRUE;
    caps_.maxVertexInputAttributes = l.maxVertexInputAttributes;

    caps_.samplerYcbcrConversion = hasYcbcr_;
    caps_.externalMemoryHardwareBuffer = hasAhb_;
    caps_.queueFamilyForeign = hasForeignQueue_;
    caps_.externalSemaphoreFd = false;

    const VkPhysicalDeviceMemoryProperties& mp = allocator_.properties();
    caps_.heaps.clear();
    caps_.deviceLocalBytes = caps_.hostVisibleBytes = 0;
    for (u32 i = 0; i < mp.memoryHeapCount; ++i) {
        GpuMemoryHeap h;
        h.bytes = mp.memoryHeaps[i].size;
        h.deviceLocal = (mp.memoryHeaps[i].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) != 0;
        caps_.heaps.push_back(h);
        if (h.deviceLocal) caps_.deviceLocalBytes += h.bytes;
    }
    for (u32 i = 0; i < mp.memoryTypeCount; ++i) {
        if (mp.memoryTypes[i].propertyFlags & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT) {
            caps_.hostVisibleBytes = std::max<u64>(caps_.hostVisibleBytes, mp.memoryHeaps[mp.memoryTypes[i].heapIndex].size);
        }
        if (mp.memoryTypes[i].propertyFlags & VK_MEMORY_PROPERTY_LAZILY_ALLOCATED_BIT) caps_.lazyAttachments = true;
    }
    caps_.unifiedMemory = allocator_.unified();
}

// =============================================================================
// Cache de pipeline persistido (Fase 8I, §62 e §176)
//
// O arquivo é um CABEÇALHO NOSSO + o blob do driver:
//
//   magic "AUREAPC\0" · formato · versão (impressão digital do SPIR-V) ·
//   fornecedor · dispositivo · versão do driver · UUID do cache · tamanho ·
//   FNV-1a 64 do blob
//
// Motivo: o driver deveria recusar um cache que não é dele, mas há drivers de
// celular que CAEM ao ler dado truncado ou de outra versão — e um cache que
// derruba a abertura derruba toda abertura seguinte. Então: (1) o blob só vai
// ao driver se o cabeçalho, o tamanho e a soma batem, e o cabeçalho do PRÓPRIO
// Vulkan dentro do blob confere com este aparelho; (2) uma marca
// ".carregando" é gravada antes de entregar o blob e apagada depois — se ela
// sobreviveu, a carga anterior matou o processo e o cache é apagado sem ser
// lido; (3) app atualizado (SPIR-V novo) descarta o arquivo em vez de deixá-lo
// crescer com entradas mortas. Rejeitado → apagado → recompila (e regrava).
// =============================================================================
namespace {

constexpr char kCacheMagic[8] = {'A', 'U', 'R', 'E', 'A', 'P', 'C', '\0'};
constexpr u32 kCacheFormat = 1;
constexpr usize kCacheMaxBytes = 64ull * 1024 * 1024;

struct CacheFileHeader {
    char magic[8];
    u32  format;
    u32  headerBytes;
    u64  tag;            ///< BackendConfig::pipelineCacheTag
    u32  vendorId;
    u32  deviceId;
    u32  driverVersion;
    u32  reserved;
    u8   uuid[VK_UUID_SIZE];
    u64  dataBytes;
    u64  checksum;
};
static_assert(sizeof(CacheFileHeader) == 72, "cabecalho do cache com tamanho fixo");

u64 fnv1a(const u8* p, usize n) noexcept {
    u64 h = 1469598103934665603ull;
    for (usize i = 0; i < n; ++i) { h ^= p[i]; h *= 1099511628211ull; }
    return h;
}

CacheFileHeader header_for(const VkPhysicalDeviceProperties& p, u64 tag) noexcept {
    CacheFileHeader h{};
    std::memcpy(h.magic, kCacheMagic, sizeof(h.magic));
    h.format = kCacheFormat;
    h.headerBytes = sizeof(CacheFileHeader);
    h.tag = tag;
    h.vendorId = p.vendorID;
    h.deviceId = p.deviceID;
    h.driverVersion = p.driverVersion;
    std::memcpy(h.uuid, p.pipelineCacheUUID, VK_UUID_SIZE);
    return h;
}

/// Confere o arquivo inteiro. Devolve o motivo da recusa (nullptr = aceito).
const char* validate_cache_file(const std::vector<u8>& file, const CacheFileHeader& expect) noexcept {
    if (file.size() < sizeof(CacheFileHeader)) return "arquivo curto";
    CacheFileHeader h;
    std::memcpy(&h, file.data(), sizeof(h));
    if (std::memcmp(h.magic, kCacheMagic, sizeof(h.magic)) != 0) return "formato antigo ou lixo";
    if (h.format != kCacheFormat || h.headerBytes != sizeof(CacheFileHeader)) return "formato de outra versao";
    if (expect.tag != 0 && h.tag != expect.tag) return "shaders mudaram (app atualizado)";
    if (h.vendorId != expect.vendorId || h.deviceId != expect.deviceId) return "outra GPU";
    if (h.driverVersion != expect.driverVersion) return "driver atualizado";
    if (std::memcmp(h.uuid, expect.uuid, VK_UUID_SIZE) != 0) return "UUID do cache diferente";
    if (h.dataBytes != file.size() - sizeof(CacheFileHeader)) return "tamanho nao bate (truncado)";
    const u8* data = file.data() + sizeof(CacheFileHeader);
    if (fnv1a(data, static_cast<usize>(h.dataBytes)) != h.checksum) return "soma nao bate (corrompido)";
    // O cabeçalho do próprio Vulkan (VkPipelineCacheHeaderVersionOne): 16 B +
    // UUID. Conferido aqui também — é o que o driver com defeito não confere.
    if (h.dataBytes < 16 + VK_UUID_SIZE) return "blob do driver curto";
    u32 vk[4];
    std::memcpy(vk, data, sizeof(vk));
    if (vk[0] < 16 + VK_UUID_SIZE || vk[1] != VK_PIPELINE_CACHE_HEADER_VERSION_ONE) return "cabecalho Vulkan invalido";
    if (vk[2] != expect.vendorId || vk[3] != expect.deviceId) return "cabecalho Vulkan de outra GPU";
    if (std::memcmp(data + 16, expect.uuid, VK_UUID_SIZE) != 0) return "cabecalho Vulkan com outro UUID";
    return nullptr;
}

bool read_whole(const std::string& path, std::vector<u8>& out) noexcept {
    out.clear();
    std::FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return false;
    bool ok = false;
    if (std::fseek(f, 0, SEEK_END) == 0) {
        const long size = std::ftell(f);
        if (size > 0 && static_cast<usize>(size) <= kCacheMaxBytes + sizeof(CacheFileHeader)
            && std::fseek(f, 0, SEEK_SET) == 0) {
            out.resize(static_cast<usize>(size));
            ok = std::fread(out.data(), 1, out.size(), f) == out.size();
        }
    }
    std::fclose(f);
    if (!ok) out.clear();
    return ok;
}

bool file_exists(const std::string& path) noexcept {
    if (std::FILE* f = std::fopen(path.c_str(), "rb")) { std::fclose(f); return true; }
    return false;
}

} // namespace

void Backend::load_pipeline_cache() noexcept {
    cacheInfo_ = PipelineCacheInfo{};
    pipelineCacheDirty_ = false;
    std::vector<u8> file;
    const u8* initial = nullptr;
    usize initialBytes = 0;
    std::string guard;
    if (config_.cacheDirectory && *config_.cacheDirectory) {
        cachePath_ = std::string(config_.cacheDirectory) + "/aurea_pipeline_cache.bin";
        guard = cachePath_ + ".carregando";
        VkPhysicalDeviceProperties p{};
        instanceFunctions_.vkGetPhysicalDeviceProperties(physical_, &p);
        cacheHeader_.resize(sizeof(CacheFileHeader));
        const CacheFileHeader expect = header_for(p, config_.pipelineCacheTag);
        std::memcpy(cacheHeader_.data(), &expect, sizeof(expect));

        if (file_exists(guard)) {
            // A carga anterior não chegou ao fim: o driver caiu lendo o blob.
            AUREA_LOG_WARN("vulkan: a ultima carga do cache de pipeline derrubou o app; cache apagado");
            std::remove(cachePath_.c_str());
            std::remove(guard.c_str());
            cacheInfo_.load = PipelineCacheInfo::Load::CrashGuard;
        } else if (!read_whole(cachePath_, file)) {
            cacheInfo_.load = PipelineCacheInfo::Load::Missing;
        } else if (const char* why = validate_cache_file(file, expect)) {
            AUREA_LOG_WARN("vulkan: cache de pipeline recusado (%s); recompilando", why);
            std::remove(cachePath_.c_str());
            cacheInfo_.load = PipelineCacheInfo::Load::Rejected;
        } else {
            initial = file.data() + sizeof(CacheFileHeader);
            initialBytes = file.size() - sizeof(CacheFileHeader);
        }
    }

    VkPipelineCacheCreateInfo info{VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO};
    info.initialDataSize = initialBytes;
    info.pInitialData = initial;
    if (initial) {
        if (std::FILE* g = std::fopen(guard.c_str(), "wb")) std::fclose(g);
    }
    const VkResult r = deviceFunctions_.vkCreatePipelineCache(device_, &info, nullptr, &pipelineCache_);
    if (initial) std::remove(guard.c_str());
    if (r != VK_SUCCESS) {
        if (initial) {
            AUREA_LOG_WARN("vulkan: driver recusou o cache de pipeline; recompilando");
            std::remove(cachePath_.c_str());
            cacheInfo_.load = PipelineCacheInfo::Load::Rejected;
        }
        info.initialDataSize = 0;
        info.pInitialData = nullptr;
        (void)deviceFunctions_.vkCreatePipelineCache(device_, &info, nullptr, &pipelineCache_);
    } else if (initial) {
        cacheInfo_.load = PipelineCacheInfo::Load::Loaded;
        cacheInfo_.loadedBytes = initialBytes;
        AUREA_LOG_INFO("vulkan: cache de pipeline carregado (%zu KB)", initialBytes / 1024);
    }
}

void Backend::save_pipeline_cache() noexcept {
    if (!device_ || !pipelineCache_ || cachePath_.empty() || cacheHeader_.size() != sizeof(CacheFileHeader)) return;
    // Drivers can update a pipeline-cache blob without changing its size.
    // Track successful pipeline creation instead of treating size as identity.
    if (!pipelineCacheDirty_ && file_exists(cachePath_)) return;
    usize size = 0;
    if (deviceFunctions_.vkGetPipelineCacheData(device_, pipelineCache_, &size, nullptr) != VK_SUCCESS || size == 0) return;
    if (size > kCacheMaxBytes) {
        AUREA_LOG_WARN("vulkan: cache de pipeline grande demais (%zu KB); nao gravado", size / 1024);
        return;
    }
    // O cache só acelera a próxima abertura. Sem memória para copiá-lo, fica
    // para depois: um vetor sem memória derrubava o app (2246).
    const std::unique_ptr<u8[]> file(new (std::nothrow) u8[sizeof(CacheFileHeader) + size]);
    if (!file) return;
    if (deviceFunctions_.vkGetPipelineCacheData(device_, pipelineCache_, &size, file.get() + sizeof(CacheFileHeader)) != VK_SUCCESS) return;
    CacheFileHeader h;
    std::memcpy(&h, cacheHeader_.data(), sizeof(h));
    h.dataBytes = size;
    h.checksum = fnv1a(file.get() + sizeof(CacheFileHeader), size);
    std::memcpy(file.get(), &h, sizeof(h));

    // 18/12/2026 (Wipe Clock: aplicar e remover congelava por segundos): esta
    // gravação roda na aurea-render com o renderMutex_ preso, logo depois de cada
    // pipeline novo, e reescreve o cache inteiro (até 64 MB). O fsync do arquivo e
    // da pasta parava o quadro seguinte (e o disco do aparelho) no eMMC barato.
    // O cache só acelera a próxima abertura: um arquivo cortado por queda de
    // energia não passa no checksum (Load::Rejected) e é refeito. Sem fsync.
    fileio::AtomicWriteOptions cacheWrite;
    cacheWrite.fsync = false;
    if (!fileio::write_atomic(cachePath_, file.get(), sizeof(CacheFileHeader) + size, cacheWrite).ok()) return;
    pipelineCacheDirty_ = false;
    cacheInfo_.savedBytes = size;
    ++cacheInfo_.saves;
}

// =============================================================================
// Contextos de frame
// =============================================================================
Status Backend::create_frames() noexcept {
    for (u32 i = 0; i < framesInFlight_; ++i) {
        FrameContext& f = frames_[i];
        VkCommandPoolCreateInfo pi{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
        pi.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
        pi.queueFamilyIndex = graphicsFamily_;
        if (const Status s = check(deviceFunctions_.vkCreateCommandPool(device_, &pi, nullptr, &f.pool), "vkCreateCommandPool"); !s.ok()) return s;
        VkCommandBufferAllocateInfo ai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        ai.commandPool = f.pool;
        ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        ai.commandBufferCount = 1;
        if (const Status s = check(deviceFunctions_.vkAllocateCommandBuffers(device_, &ai, &f.cmd), "vkAllocateCommandBuffers"); !s.ok()) return s;
        f.commandBuffers.push_back(f.cmd);
        VkFenceCreateInfo fi{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        fi.flags = VK_FENCE_CREATE_SIGNALED_BIT;   // o primeiro wait não pode travar
        if (const Status s = check(deviceFunctions_.vkCreateFence(device_, &fi, nullptr, &f.fence), "vkCreateFence"); !s.ok()) return s;
        VkSemaphoreCreateInfo si{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
        if (const Status s = check(deviceFunctions_.vkCreateSemaphore(device_, &si, nullptr, &f.acquired), "vkCreateSemaphore"); !s.ok()) return s;
        f.uniforms.initialize(this, 256 * 1024, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, "anel-uniforms");
        f.staging.initialize(this, 4 * 1024 * 1024, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, "anel-staging");
        if (timersEnabled_) {
            VkQueryPoolCreateInfo qi{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
            qi.queryType = VK_QUERY_TYPE_TIMESTAMP;
            qi.queryCount = kMaxTimers * 2 + 2;
            if (deviceFunctions_.vkCreateQueryPool(device_, &qi, nullptr, &f.queries) == VK_SUCCESS) f.queryCount = qi.queryCount;
        }
        f.timerLabels.reserve(kMaxTimers);
        f.deferred.reserve(64);
    }
    return OkStatus;
}

void Backend::destroy_frames() noexcept {
    for (FrameContext& f : frames_) {
        f.uniforms.shutdown();
        f.staging.shutdown();
        for (VkDescriptorPool p : f.descriptorPools) deviceFunctions_.vkDestroyDescriptorPool(device_, p, nullptr);
        f.descriptorPools.clear();
        if (f.queries) deviceFunctions_.vkDestroyQueryPool(device_, f.queries, nullptr);
        if (f.acquired) deviceFunctions_.vkDestroySemaphore(device_, f.acquired, nullptr);
        if (f.fence) deviceFunctions_.vkDestroyFence(device_, f.fence, nullptr);
        if (f.pool) deviceFunctions_.vkDestroyCommandPool(device_, f.pool, nullptr);
        f = FrameContext{};
    }
}

// =============================================================================
// Recursos de reserva: o que um slot não amarrado enxerga. Todo slot declarado
// num shader precisa de descritor válido; a textura preta 1x1 e o buffer vazio
// garantem isso sem cada passe ter de pensar nos slots que não usa.
// =============================================================================
Status Backend::create_dummies() noexcept {
    VkSamplerCreateInfo si{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    si.magFilter = si.minFilter = VK_FILTER_LINEAR;
    si.addressModeU = si.addressModeV = si.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    si.maxLod = 0.0f;
    if (const Status s = check(deviceFunctions_.vkCreateSampler(device_, &si, nullptr, &defaultSampler_), "vkCreateSampler"); !s.ok()) return s;

    TextureDesc d;
    d.width = d.height = 1;
    d.format = SurfaceFormat::RGBA8;
    d.sampled = true;
    d.transferDst = true;
    d.debugName = "reserva-amostrada";
    auto t = create_texture(d);
    if (!t.ok()) return t.status();
    dummyTexture_ = t->id;
    const u8 black[4] = {0, 0, 0, 0};
    if (const Status s = upload_texture(*t, black, 4); !s.ok()) return s;

    TextureDesc ds;
    ds.width = ds.height = 1;
    ds.format = SurfaceFormat::RGBA16F;
    ds.sampled = false;
    ds.storage = true;
    ds.debugName = "reserva-storage";
    auto st = create_texture(ds);
    if (!st.ok()) return st.status();
    dummyStorage_ = st->id;
    struct Ctx { Backend* b; u64 id; } ctx{this, dummyStorage_};
    if (const Status s = submit_immediate([](Backend& b, VkCommandBuffer cmd, void* p) {
            Texture* tex = b.texture(static_cast<Ctx*>(p)->id);
            if (tex) b.transition(cmd, *tex, ResourceState::StorageReadWrite, true);
        }, &ctx); !s.ok()) {
        return s;
    }

    BufferDesc bd;
    bd.bytes = 256;
    // Unbound descriptors share this fallback, including the dynamic uniform
    // binding. Vulkan requires every descriptor's buffer usage to match even
    // when the active shader does not read that binding.
    bd.usage = BufferUsage::Storage | BufferUsage::Uniform;
    bd.debugName = "reserva-buffer";
    auto b = create_buffer(bd);
    if (!b.ok()) return b.status();
    dummyBuffer_ = b->id;
    return OkStatus;
}

} // namespace aurea::vk
