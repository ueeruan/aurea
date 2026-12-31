// =============================================================================
//  Aurea / gpu / vulkan / VulkanBackend.hpp
//
//  O renderer real do Aurea no Android — e o mesmo código roda no host de
//  testes (Windows/Linux), sem superfície, para os testes visuais usarem os
//  MESMOS shaders SPIR-V e o MESMO caminho de comandos do aparelho.
//
//  Peças (uma responsabilidade cada):
//
//    MemoryAllocator   blocos por tipo de memória, subalocação com lista livre,
//                      alocação dedicada para o que é grande. Nada de
//                      vkAllocateMemory por textura.
//    FrameContext      um por frame em voo: command pool, command buffer,
//                      fence, semáforo de aquisição, pools de descritor, anel
//                      de uniforms, anel de staging, timestamp queries e fila
//                      de destruição adiada. CPU grava o N+1 enquanto a GPU
//                      executa o N.
//    Swapchain         ANativeWindow → VkSurface → swapchain FIFO, com
//                      pré-rotação e recriação sem tocar no resto.
//    Caches            pipeline (persistido em disco), render pass, framebuffer,
//                      layout de pipeline, conversão YCbCr, sampler.
//    CommandListImpl   tradução de `CommandList`: barreiras mínimas a partir do
//                      estado rastreado, descritores montados por draw a partir
//                      de slots, uniforms no anel do frame.
// =============================================================================
#pragma once

#include "VulkanLoader.hpp"
#include "aurea/render/GPUBackend.hpp"

#include <cstdio>
#include <mutex>
#include <string>
#if defined(AUREA_VK_HOST_PRESENT)
#include <atomic>
#include <condition_variable>
#endif
#include <unordered_map>
#include <vector>

#if defined(VK_USE_PLATFORM_ANDROID_KHR)
struct AHardwareBuffer;
#endif

namespace aurea::vk {

[[nodiscard]] Status check(VkResult r, const char* what) noexcept;
[[nodiscard]] const char* result_name(VkResult r) noexcept;
[[nodiscard]] VkFormat to_vk(SurfaceFormat f) noexcept;
[[nodiscard]] VkFormat to_vk(VertexFormat f) noexcept;
[[nodiscard]] VkCompareOp to_vk(CompareOp c) noexcept;
[[nodiscard]] bool is_depth_format(VkFormat f) noexcept;
[[nodiscard]] VkImageAspectFlags aspect_of(VkFormat f) noexcept;
[[nodiscard]] SurfaceFormat from_vk(VkFormat f) noexcept;

// -----------------------------------------------------------------------------
// Pool de handles: índice + geração empacotados no u64 do motor. Busca O(1),
// e um handle velho (destruído) nunca resolve para o objeto novo do slot.
// -----------------------------------------------------------------------------
template <typename T>
class HandlePool {
public:
    u64 add(T&& value) {
        u32 index;
        if (!free_.empty()) {
            index = free_.back();
            free_.pop_back();
        } else {
            index = static_cast<u32>(slots_.size());
            slots_.emplace_back();
        }
        Slot& s = slots_[index];
        s.value = std::move(value);
        s.alive = true;
        return (static_cast<u64>(s.generation) << 32) | (index + 1u);
    }
    T* get(u64 id) noexcept {
        const u32 index = static_cast<u32>(id & 0xFFFFFFFFu);
        if (index == 0 || index > slots_.size()) return nullptr;
        Slot& s = slots_[index - 1];
        if (!s.alive || s.generation != static_cast<u32>(id >> 32)) return nullptr;
        return &s.value;
    }
    const T* get(u64 id) const noexcept { return const_cast<HandlePool*>(this)->get(id); }
    bool remove(u64 id, T& out) {
        T* v = get(id);
        if (!v) return false;
        const u32 index = static_cast<u32>(id & 0xFFFFFFFFu) - 1u;
        out = std::move(*v);
        slots_[index].alive = false;
        ++slots_[index].generation;
        free_.push_back(index);
        return true;
    }
    template <typename Fn>
    void for_each(Fn&& fn) {
        for (u32 i = 0; i < slots_.size(); ++i) {
            if (slots_[i].alive) fn((static_cast<u64>(slots_[i].generation) << 32) | (i + 1u), slots_[i].value);
        }
    }
    [[nodiscard]] u32 count() const noexcept {
        return static_cast<u32>(slots_.size() - free_.size());
    }
    void clear() { slots_.clear(); free_.clear(); }

private:
    struct Slot { T value{}; u32 generation = 1; bool alive = false; };
    std::vector<Slot> slots_;
    std::vector<u32> free_;
};

// -----------------------------------------------------------------------------
// Memória
// -----------------------------------------------------------------------------
struct Allocation {
    VkDeviceMemory memory = VK_NULL_HANDLE;
    VkDeviceSize   offset = 0;
    VkDeviceSize   size = 0;
    u32            memoryType = 0;
    u32            block = kInvalidIndex;   ///< kInvalidIndex = dedicada
    void*          mapped = nullptr;
    VkResult       failure = VK_SUCCESS;  ///< original driver error on an invalid allocation
    [[nodiscard]] bool valid() const noexcept { return memory != VK_NULL_HANDLE; }
};

class MemoryAllocator {
public:
    void initialize(VkPhysicalDevice physical, VkDevice device,
                    const InstanceDispatch& instanceFunctions, DeviceDispatch& deviceFunctions) noexcept;
    void shutdown() noexcept;

    /// `required`: propriedades obrigatórias; `preferred`: desejáveis.
    /// `hostPointer`: o chamador usa `Allocation::mapped` (buffers, staging).
    /// Imagens passam false: em 32 bits a memória delas não é mapeada no
    /// processo (AddressSpace.hpp). Optional eager maps may fail, but callers
    /// requiring a CPU pointer never receive valid, unmapped memory.
    [[nodiscard]] Allocation allocate(const VkMemoryRequirements& req, VkMemoryPropertyFlags required,
                                      VkMemoryPropertyFlags preferred, bool dedicated,
                                      const char* debugName, bool hostPointer = true) noexcept;
    void free(const Allocation& a) noexcept;
    /// Release unused slabs after deferred resource destruction. Live block
    /// indices stay stable because Allocation stores them.
    void trim_empty_blocks() noexcept;
    /// Failure-only diagnostics; does not reclaim or change admission policy.
    void log_memory_breakdown() noexcept;

    [[nodiscard]] u64 reserved_bytes() const noexcept { return reserved_; }
    [[nodiscard]] u64 used_bytes() const noexcept { return used_; }
    [[nodiscard]] u32 block_count() const noexcept { return static_cast<u32>(blocks_.size()); }
    [[nodiscard]] u32 allocation_count() const noexcept { return allocations_; }
    [[nodiscard]] bool unified() const noexcept { return unified_; }
    [[nodiscard]] const VkPhysicalDeviceMemoryProperties& properties() const noexcept { return props_; }

private:
    const InstanceDispatch* instanceFunctions_ = nullptr;
    DeviceDispatch* deviceFunctions_ = nullptr;
    struct Range { VkDeviceSize offset; VkDeviceSize size; };
    struct Block {
        VkDeviceMemory memory = VK_NULL_HANDLE;
        VkDeviceSize size = 0;
        // Request class, independent of driver granularity/alignment. Small
        // long-lived resources cannot pin a slab opened for larger transients.
        VkDeviceSize sizeClass = 0;
        u32 memoryType = 0;
        void* mapped = nullptr;
        std::vector<Range> free;   ///< ordenado por offset, coalescido
        VkDeviceSize used = 0;
    };
    [[nodiscard]] u32 find_type(u32 bits, VkMemoryPropertyFlags required,
                                VkMemoryPropertyFlags preferred) const noexcept;

    VkDevice device_ = VK_NULL_HANDLE;
    VkPhysicalDeviceMemoryProperties props_{};
    VkDeviceSize granularity_ = 1;
    std::vector<Block> blocks_;
    u64 reserved_ = 0;
    u64 used_ = 0;
    u32 allocations_ = 0;
    bool unified_ = false;
    std::mutex mutex_;
};

// -----------------------------------------------------------------------------
// Recursos
// -----------------------------------------------------------------------------
struct Texture {
    VkImage       image = VK_NULL_HANDLE;
    VkImageView   view = VK_NULL_HANDLE;
    Allocation    alloc{};
    TextureDesc   desc{};
    VkFormat      format = VK_FORMAT_UNDEFINED;
    VkImageLayout layout = VK_IMAGE_LAYOUT_UNDEFINED;
    ResourceState state = ResourceState::Undefined;
    bool          ownsImage = true;          ///< false: imagem do swapchain
    // Imagem externa (AHardwareBuffer do decoder)
    bool          external = false;
    bool          externalRgb = false;   ///< amostra sai em RGB
    u64           colorKey = 0;          ///< matriz/faixa da conversão da view
    bool          acquiredThisFrame = false;
    VkDeviceMemory importedMemory = VK_NULL_HANDLE;
    u64           ycbcrSampler = 0;
    void*         nativeBuffer = nullptr;
    u64           lastUsedFrame = 0;
    /// Só cor. Um serve a todos os load ops: passes que só diferem em
    /// load/store são compatíveis (Vulkan, "Render Pass Compatibility").
    VkFramebuffer framebuffer = VK_NULL_HANDLE;
    /// Framebuffers cor+profundidade (3D), por profundidade.
    struct DepthFramebuffer { u64 depth = 0; u64 lastUsed = 0; VkFramebuffer fb = VK_NULL_HANDLE; };
    std::vector<DepthFramebuffer> depthFramebuffers;
};

struct Buffer {
    VkBuffer   buffer = VK_NULL_HANDLE;
    Allocation alloc{};
    BufferDesc desc{};
};

struct ShaderModule {
    VkShaderModule module = VK_NULL_HANDLE;
    ShaderStage stage = ShaderStage::Fragment;
    /// Chave do conteúdo (SPIR-V + estágio) no cache de módulos; 0 = módulo
    /// exclusivo deste handle (não entra na identidade de pipeline).
    u64 sharedKey = 0;
};

struct PipelineObject {
    VkPipeline pipeline = VK_NULL_HANDLE;
    VkPipelineLayout layout = VK_NULL_HANDLE;
    VkDescriptorSetLayout setLayout = VK_NULL_HANDLE;
    VkPipelineBindPoint bindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    u64 sharedKey = 0;   ///< chave no cache de pipelines; 0 = exclusivo deste handle
    /// 1.0.6: chave estável entre aberturas (identidade ou nome) para o guarda
    /// de travamento do driver; 0 = sem guarda.
    u64 guardKey = 0;
    char guardName[48]{};   ///< cópia do debugName, para o log do guarda
};

/// Tudo que `create_pipeline` entrega ao driver, em palavras: dois pedidos
/// com a mesma identidade recebem o MESMO VkPipeline.
struct PipelineIdentity {
    static constexpr u32 kMaxWords = 64;
    u64 words[kMaxWords]{};
    u32 count = 0;
    void push(u64 v) noexcept { if (count < kMaxWords) words[count++] = v; }
    [[nodiscard]] u64 hash() const noexcept;
    friend bool operator==(const PipelineIdentity& a, const PipelineIdentity& b) noexcept {
        if (a.count != b.count) return false;
        for (u32 i = 0; i < a.count; ++i) if (a.words[i] != b.words[i]) return false;
        return true;
    }
};

struct SamplerObject {
    VkSampler sampler = VK_NULL_HANDLE;
    VkSamplerYcbcrConversion conversion = VK_NULL_HANDLE;   ///< só em sampler de vídeo externo
    bool shared = false;   ///< do cache: não é destruído pelo handle
};

// -----------------------------------------------------------------------------
// Anel linear host-visible (uniforms, staging). Cresce com um bloco extra no
// frame em que não coube; no reset, os extras viram um bloco único maior.
// -----------------------------------------------------------------------------
class HostRing {
public:
    void initialize(class Backend* backend, VkDeviceSize capacity, VkBufferUsageFlags usage,
                    const char* name) noexcept;
    void shutdown() noexcept;
    void reset() noexcept;
    /// Reserva `size` bytes alinhados. Devolve buffer, offset e ponteiro.
    [[nodiscard]] bool allocate(VkDeviceSize size, VkDeviceSize align, VkBuffer& outBuffer,
                                VkDeviceSize& outOffset, void*& outPtr) noexcept;
    [[nodiscard]] VkDeviceSize used() const noexcept { return used_; }
    struct Stats {
        VkDeviceSize capacity = 0;
        VkDeviceSize backing = 0;
        VkDeviceSize payloadUsed = 0;
        VkDeviceSize alignedDemand = 0;
        VkDeviceSize peakAlignedDemand = 0;
        u32 chunks = 0;
    };
    [[nodiscard]] Stats stats() const noexcept;

private:
    struct Chunk { VkBuffer buffer = VK_NULL_HANDLE; Allocation alloc{}; VkDeviceSize size = 0; };
    [[nodiscard]] bool add_chunk(VkDeviceSize size) noexcept;
    class Backend* backend_ = nullptr;
    std::vector<Chunk> chunks_;
    VkDeviceSize offset_ = 0;
    VkDeviceSize used_ = 0;
    // Demand in a hypothetical single buffer, including every alignment gap.
    // Chunk capacities include discarded tails and are not a workload peak.
    VkDeviceSize alignedDemand_ = 0;
    VkDeviceSize peakAlignedDemand_ = 0;
    VkDeviceSize initialCapacity_ = 0;
    VkBufferUsageFlags usage_ = 0;
    const char* name_ = "";
};

class Backend;

// -----------------------------------------------------------------------------
// Lista de comandos
// -----------------------------------------------------------------------------
class CommandListImpl final : public CommandList {
public:
    void bind_frame(Backend* backend, struct FrameContext* frame, VkCommandBuffer cmd) noexcept;

    void barrier(TextureHandle texture, ResourceState newState, bool discard) noexcept override;
    void begin_render_pass(const RenderPassBegin& pass) noexcept override;
    void end_render_pass() noexcept override;
    void bind_pipeline(PipelineHandle pipeline) noexcept override;
    void bind_texture(u32 slot, TextureHandle texture, SamplerHandle sampler) noexcept override;
    void bind_storage_image(u32 slot, TextureHandle texture) noexcept override;
    void bind_storage_buffer(BufferHandle buffer) noexcept override;
    void bind_storage_buffer_at(u32 slot, BufferHandle buffer) noexcept override;
    void set_uniforms(const void* data, u32 bytes) noexcept override;
    void push_constants(const void* data, u32 bytes) noexcept override;
    void set_viewport(f32 x, f32 y, f32 w, f32 h) noexcept override;
    void set_scissor(i32 x, i32 y, u32 w, u32 h) noexcept override;
    void draw(u32 vertexCount, u32 instanceCount, u32 firstVertex) noexcept override;
    void bind_vertex_buffer(u32 binding, BufferHandle buffer, u64 offset) noexcept override;
    void bind_index_buffer(BufferHandle buffer, u64 offset, IndexType type) noexcept override;
    void draw_indexed(u32 indexCount, u32 instanceCount, u32 firstIndex, i32 vertexOffset,
                      u32 firstInstance) noexcept override;
    void dispatch(u32 x, u32 y, u32 z) noexcept override;
    void storage_barrier() noexcept override;
    [[nodiscard]] Status copy_buffer(BufferHandle src, BufferHandle dst, u64 bytes) noexcept override;
    void copy_texture(TextureHandle src, TextureHandle dst) noexcept override;
    void copy_texture_to_buffer(TextureHandle src, BufferHandle dst) noexcept override;
    void begin_timer(const char* label) noexcept override;
    void end_timer() noexcept override;
    void begin_label(const char* label) noexcept override;
    void end_label() noexcept override;
    [[nodiscard]] Status finish_pass() noexcept override;

    [[nodiscard]] bool in_render_pass() const noexcept { return inRenderPass_; }
    [[nodiscard]] VkCommandBuffer handle() const noexcept { return cmd_; }

private:
    [[nodiscard]] bool flush_descriptors() noexcept;
    [[nodiscard]] bool prepare_draw() noexcept;

    Backend* backend_ = nullptr;
    FrameContext* frame_ = nullptr;
    VkCommandBuffer cmd_ = VK_NULL_HANDLE;
    bool inRenderPass_ = false;
    u32 targetWidth_ = 0, targetHeight_ = 0;

    const PipelineObject* pipeline_ = nullptr;
    struct TexBinding { u64 texture = 0; u64 sampler = 0; };
    TexBinding textures_[binding::kTextureSlots]{};
    u64 storageImages_[binding::kStorageImageSlots]{};
    u64 storageBuffer_ = 0;
    u64 storageBuffer1_ = 0;   ///< binding 16 (kStorageBuffer1)
    VkBuffer uniformBuffer_ = VK_NULL_HANDLE;
    u32 uniformOffset_ = 0;
    u32 uniformSize_ = 0;
    VkDescriptorSet lastSet_ = VK_NULL_HANDLE;
    bool dirty_ = true;
    // Command buffers do not inherit native state. Keep the bindings that the
    // CommandList API permits callers to reuse across complete graph passes.
    struct VertexBinding { VkBuffer buffer = VK_NULL_HANDLE; VkDeviceSize offset = 0; };
    std::vector<VertexBinding> vertices_;
    VkBuffer indexBuffer_ = VK_NULL_HANDLE;
    VkDeviceSize indexOffset_ = 0;
    VkIndexType indexType_ = VK_INDEX_TYPE_UINT16;
    VkViewport viewport_{};
    VkRect2D scissor_{};
    bool hasViewport_ = false, hasScissor_ = false;
    VkPipelineLayout pushLayout_ = VK_NULL_HANDLE;
    u8 pushData_[binding::kPushConstantBytes]{};
    u32 pushBytes_ = 0, labelDepth_ = 0;
    /// 1.0.6: compute pipelines whose first vkCmdDispatch in this process has
    /// already returned. Until then the dispatch runs under the driver crash
    /// guard (Backend::guard_begin); this list is per command list, so no lock.
    std::vector<VkPipeline> provenDispatch_;
};

// -----------------------------------------------------------------------------
// Contexto de frame
// -----------------------------------------------------------------------------
struct DeferredRelease {
    void (*fn)(void*) = nullptr;
    void* ctx = nullptr;
};

/// O que um conjunto de descritores aponta. O deslocamento do uniform fica de
/// fora (é dinâmico): desenhos que só mudam ele usam o mesmo conjunto.
struct DescriptorKey {
    static constexpr u32 kWords = binding::kTextureSlots * 2 + binding::kStorageImageSlots + 6;
    u64 word[kWords]{};
    [[nodiscard]] bool operator==(const DescriptorKey& o) const noexcept {
        for (u32 i = 0; i < kWords; ++i) if (word[i] != o.word[i]) return false;
        return true;
    }
};
struct DescriptorKeyHash {
    [[nodiscard]] usize operator()(const DescriptorKey& k) const noexcept {
        u64 h = 0xcbf29ce484222325ull;
        for (const u64 w : k.word) { h ^= w; h *= 0x9E3779B97F4A7C15ull; h ^= h >> 29; }
        return static_cast<usize>(h);
    }
};

struct FrameContext {
    VkCommandPool   pool = VK_NULL_HANDLE;
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    std::vector<VkCommandBuffer> commandBuffers;
    u32 commandBufferCount = 0;
    u32 passesInCommandBuffer = 0;
    bool offscreen = false;
    VkFence         fence = VK_NULL_HANDLE;
    VkSemaphore     acquired = VK_NULL_HANDLE;
    std::vector<VkDescriptorPool> descriptorPools;
    u32             descriptorPoolCursor = 0;
    /// Conjuntos já escritos neste quadro. Uma cena 3D com sombras repete as mesmas
    /// texturas em cada passe e gastava um conjunto novo por desenho: no Adreno isso
    /// acabava em aborto dentro de vkAllocateDescriptorSets ao abrir o projeto.
    std::unordered_map<DescriptorKey, VkDescriptorSet, DescriptorKeyHash> descriptorSets;
    HostRing        uniforms;
    HostRing        staging;
    VkQueryPool     queries = VK_NULL_HANDLE;
    u32             queryCount = 0;
    std::vector<const char*> timerLabels;   ///< pares de queries (início, fim)
    std::vector<u32> timerStack;
    bool            timersWritten = false;
    std::vector<DeferredRelease> deferred;
    std::vector<u64> externalAcquired;       ///< texturas externas lidas neste frame
    u64             frameNumber = 0;
    bool            submitted = false;
};

// -----------------------------------------------------------------------------
// O backend
// -----------------------------------------------------------------------------
class Backend final : public GPUBackend {
public:
    Backend() = default;
    ~Backend() override;

    Backend(const Backend&) = delete;
    Backend& operator=(const Backend&) = delete;

    [[nodiscard]] const char* name() const noexcept override { return "Vulkan"; }
    [[nodiscard]] const GPUCapabilities& capabilities() const noexcept override { return caps_; }
    /// Módulos sob demanda (como no GLES): cada renderer (prévia, export,
    /// pré-render) cria só os shaders dos pipelines que usa. Nos ANRs do vivo
    /// V2026 (PowerVR GE8320) a thread de render passa dezenas de segundos no
    /// parser de SPIR-V do driver (libufwriter BILParseStream); criar todos os
    /// ~200 módulos a cada renderer multiplicava esse custo no "Preparando".
    [[nodiscard]] bool defer_shader_creation() const noexcept override { return true; }

    [[nodiscard]] Status initialize(const BackendConfig& config) noexcept override;
    void shutdown() noexcept override;

    [[nodiscard]] Status attach_surface(const SurfaceDesc& desc) noexcept override;
    void detach_surface() noexcept override;
    [[nodiscard]] Status resize_surface(u32 width, u32 height) noexcept override;
#if defined(AUREA_VK_HOST_PRESENT)
    [[nodiscard]] bool has_surface() const noexcept override { return swapchain_ != VK_NULL_HANDLE || host_.active; }
#else
    [[nodiscard]] bool has_surface() const noexcept override { return swapchain_ != VK_NULL_HANDLE; }
#endif

    [[nodiscard]] Status begin_frame(FrameBegin& out) noexcept override;
    [[nodiscard]] Status end_frame() noexcept override;
    [[nodiscard]] bool can_discard_frame() const noexcept override { return true; }
    [[nodiscard]] Status discard_frame() noexcept override;
    [[nodiscard]] Status begin_offscreen_frame(FrameBegin& out) noexcept override;
#if defined(AUREA_VK_HOST_PRESENT)
    // O aluguel prende uma imagem do SWAPCHAIN; na apresentação no host não há.
    [[nodiscard]] bool can_lease_presentable_frame() const noexcept override { return !host_.active; }
#else
    [[nodiscard]] bool can_lease_presentable_frame() const noexcept override { return true; }
#endif
    [[nodiscard]] Status begin_presentable_frame_lease() noexcept override;
    [[nodiscard]] Status begin_leased_frame(FrameBegin& out) noexcept override;
    void end_presentable_frame_lease() noexcept override;

    [[nodiscard]] Result<TextureHandle>  create_texture(const TextureDesc& desc) noexcept override;
    [[nodiscard]] Result<BufferHandle>   create_buffer(const BufferDesc& desc) noexcept override;
    [[nodiscard]] Result<SamplerHandle>  create_sampler(const SamplerDesc& desc) noexcept override;
    [[nodiscard]] Result<ShaderHandle>   create_shader(const ShaderDesc& desc) noexcept override;
    /// Plugins: o SPIR-V do glslang entra direto, como o embutido.
    [[nodiscard]] Result<ShaderHandle>   create_runtime_shader(const ShaderDesc& desc, std::string* error) noexcept override;
    [[nodiscard]] Result<PipelineHandle> create_pipeline(const PipelineDesc& desc) noexcept override;

    void destroy_texture(TextureHandle h) noexcept override;
    void retire_texture(TextureHandle h, u64 lastUsedFrame) noexcept override;
    void destroy_buffer(BufferHandle h) noexcept override;
    void destroy_sampler(SamplerHandle h) noexcept override;
    void destroy_shader(ShaderHandle h) noexcept override;
    void destroy_pipeline(PipelineHandle h) noexcept override;

    [[nodiscard]] TextureDesc texture_desc(TextureHandle h) const noexcept override;

    [[nodiscard]] Status upload_texture(TextureHandle dst, const void* data, u32 bytesPerRow) noexcept override;
    [[nodiscard]] Status write_buffer(BufferHandle dst, usize offset, const void* data, usize bytes) noexcept override;
    [[nodiscard]] Status map_buffer(BufferHandle buffer, void*& outPtr) noexcept override;
    void unmap_buffer(BufferHandle buffer) noexcept override;
    [[nodiscard]] Status upload_texture_level(TextureHandle dst, u32 mipLevel, u32 layer, const void* data,
                                              usize bytes) noexcept override;
    [[nodiscard]] Status generate_mipmaps(TextureHandle texture) noexcept override;
    [[nodiscard]] Status read_texture(TextureHandle src, void* outData, u32 bytesPerRow) noexcept override;

    [[nodiscard]] Result<ExternalTexture> import_external_image(const ExternalImageDesc& img) noexcept override;
    [[nodiscard]] Result<TextureHandle> create_shared_render_target(u32 width, u32 height,
                                                                    void** nativeBuffer) noexcept override;
    void release_external_image(TextureHandle imported) noexcept override;
    u32 trim_external_images() noexcept override;
    void begin_external_image_scope() noexcept override { ++externalImageScopes_; }
    void end_external_image_scope() noexcept override { if (externalImageScopes_) --externalImageScopes_; }
    void defer_until_gpu_done(void (*fn)(void*), void* ctx) noexcept override;

    void wait_idle() noexcept override;
    [[nodiscard]] bool has_pending_gpu_work() const noexcept override;
    [[nodiscard]] Status poll_export_work(Status* completedFailure = nullptr) noexcept override;
    void set_export_pass_split(bool split, u32 passes = 1) noexcept override;
    [[nodiscard]] bool export_pass_split() const noexcept override { return passesPerCommandBuffer_ != 0; }
    [[nodiscard]] u32 export_pass_budget() const noexcept override { return passesPerCommandBuffer_; }
    [[nodiscard]] u64 last_submitted_frame() const noexcept override;
    [[nodiscard]] Status wait_frame(u64 frameNumber, u64 timeoutNs) noexcept override;
    /// Mensagens da camada de validação (erros / avisos) desde o início do
    /// processo. Os testes de GPU exigem zero erros quando a camada existe.
    [[nodiscard]] static u32 validation_errors() noexcept;
    [[nodiscard]] static u32 validation_warnings() noexcept;
    [[nodiscard]] u32 read_gpu_timings(GpuTiming* out, u32 capacity, f32* totalMs) noexcept override;
    [[nodiscard]] bool is_device_lost() const noexcept override { return deviceLost_; }
    [[nodiscard]] bool requires_reinitialization() const noexcept override { return deviceLost_ || !recordingStatus_.ok(); }
    [[nodiscard]] Status prepare_reinitialization(u64 timeoutNs) noexcept override;
    [[nodiscard]] u32 frames_in_flight() const noexcept override { return framesInFlight_; }
    [[nodiscard]] GpuMemoryStats memory_stats() const noexcept override;
    [[nodiscard]] GpuMemoryBudget memory_budget() const noexcept override;
    void log_memory_breakdown() noexcept override;
    void save_pipeline_cache() noexcept override;
    [[nodiscard]] PipelineCacheInfo pipeline_cache_info() const noexcept override { return cacheInfo_; }

    // --- Internos, usados pelas peças do backend -----------------------------
    [[nodiscard]] VkDevice device() const noexcept { return device_; }
    [[nodiscard]] VkPhysicalDevice physical_device() const noexcept { return physical_; }
    [[nodiscard]] VkInstance instance() const noexcept { return instance_; }
    [[nodiscard]] InstanceDispatch& instance_dispatch() noexcept { return instanceFunctions_; }
    [[nodiscard]] const InstanceDispatch& instance_dispatch() const noexcept { return instanceFunctions_; }
    [[nodiscard]] DeviceDispatch& device_dispatch() noexcept { return deviceFunctions_; }
    [[nodiscard]] const DeviceDispatch& device_dispatch() const noexcept { return deviceFunctions_; }
    [[nodiscard]] MemoryAllocator& allocator() noexcept { return allocator_; }
    [[nodiscard]] Texture* texture(u64 id) noexcept { return textures_.get(id); }
    [[nodiscard]] Buffer* buffer(u64 id) noexcept { return buffers_.get(id); }
    [[nodiscard]] SamplerObject* sampler(u64 id) noexcept { return samplers_.get(id); }
    [[nodiscard]] const PipelineObject* pipeline(u64 id) noexcept { return pipelines_.get(id); }
    /// Objetos do driver no cache de compartilhamento (diagnóstico e testes).
    [[nodiscard]] usize shared_shader_count() const noexcept { return sharedShaders_.size(); }
    [[nodiscard]] usize shared_pipeline_count() const noexcept { return sharedPipelines_.size(); }
    [[nodiscard]] VkRenderPass render_pass(VkFormat format, LoadOp load) noexcept;
    /// Passe com profundidade. `format` UNDEFINED = só profundidade (sombra).
    [[nodiscard]] VkRenderPass render_pass(VkFormat format, LoadOp load, VkFormat depth, LoadOp depthLoad,
                                           bool storeDepth) noexcept;
    [[nodiscard]] VkFramebuffer framebuffer(Texture* color, Texture& depth, u64 depthId, LoadOp load,
                                            LoadOp depthLoad, bool storeDepth) noexcept;
    [[nodiscard]] VkFramebuffer framebuffer(Texture& t, LoadOp load) noexcept;

    /// Render pass do 3D com MSAA, MRT e resolve. Os passes 2D e o de sombra
    /// continuam nas duas formas acima (nenhuma mudança de caminho para eles).
    struct RenderPassKey {
        VkFormat color0 = VK_FORMAT_UNDEFINED;
        VkFormat color1 = VK_FORMAT_UNDEFINED;   ///< UNDEFINED = sem segundo alvo
        VkFormat depth = VK_FORMAT_UNDEFINED;
        u32      samples = 1;
        LoadOp   load = LoadOp::Clear;
        LoadOp   depthLoad = LoadOp::Clear;
        bool     storeDepth = false;
        bool     resolve = false;                ///< cor(es) resolvida(s) no fim
        bool     depthResolve = false;           ///< amostra 0 da profundidade
        friend bool operator==(const RenderPassKey&, const RenderPassKey&) noexcept = default;
    };
    [[nodiscard]] VkRenderPass render_pass(const RenderPassKey& key) noexcept;
    /// Framebuffer de um passe 3D (ids: cor 0, cor 1, profundidade, resolves).
    [[nodiscard]] VkFramebuffer framebuffer(const RenderPassKey& key, const u64 ids[6], VkImageView views[6],
                                            u32 width, u32 height) noexcept;
    [[nodiscard]] bool depth_resolve_supported() const noexcept { return depthResolve_; }
    [[nodiscard]] VkDescriptorSet allocate_set(FrameContext& frame, VkDescriptorSetLayout layout) noexcept;
    void transition(VkCommandBuffer cmd, Texture& t, ResourceState newState, bool discard) noexcept;
    [[nodiscard]] Texture& dummy_texture() noexcept { return *textures_.get(dummyTexture_); }
    [[nodiscard]] Texture& dummy_storage() noexcept { return *textures_.get(dummyStorage_); }
    [[nodiscard]] Buffer& dummy_buffer() noexcept { return *buffers_.get(dummyBuffer_); }
    [[nodiscard]] VkSampler default_sampler() const noexcept { return defaultSampler_; }
    [[nodiscard]] u32 uniform_alignment() const noexcept { return caps_.minUniformBufferOffsetAlignment; }
    [[nodiscard]] bool debug_utils() const noexcept { return debugUtils_; }
    [[nodiscard]] u32 graphics_family() const noexcept { return graphicsFamily_; }
    [[nodiscard]] u32 max_timers() const noexcept { return kMaxTimers; }
    [[nodiscard]] bool timers_enabled() const noexcept { return timersEnabled_; }
    void set_object_name(VkObjectType type, u64 handle, const char* name) noexcept;
    void destroy_texture_now(Texture& t) noexcept;
    void destroy_buffer_now(Buffer& b) noexcept;

#if defined(AUREA_VK_HOST_PRESENT)
    // --- Apresentação no host (Aurea PC, VulkanHostPresent.cpp) ---------------
    // A interface do PC (Compose Desktop sobre Direct3D) desenha POR CIMA do
    // palco, então o motor não apresenta numa janela: a thread de render
    // desenha o quadro como desenharia no swapchain, mas num anel de imagens
    // do motor, e a GPU copia o quadro pronto para buffers mapeados da CPU.
    // A UI pega o mais novo terminado sem nunca travar a thread de render.
    // Ativada por `attach_surface` com `host_present_window()` como janela.

    /// Janela-sentinela: nenhum HWND/ANativeWindow real tem este endereço.
    [[nodiscard]] static void* host_present_window() noexcept;
    struct HostFrameInfo { u32 width = 0; u32 height = 0; u32 rowBytes = 0; };
    /// Thread da UI. Copia o quadro terminado mais novo (BGRA8, sRGB, alfa
    /// pré-multiplicado, linhas de `rowBytes`) para `dst` e devolve o número
    /// de série dele; 0 = nada novo desde a última entrega (ou sem alvo).
    /// `info` sai preenchido sempre que há quadro, mesmo quando `capacity`
    /// não basta (aí devolve 0 e o quadro continua pendente).
    [[nodiscard]] u64 copy_host_frame(void* dst, usize capacity, HostFrameInfo& info) noexcept;
    /// Ritmo do "vsync" do host (padrão 60 Hz).
    void set_host_refresh_rate(f32 hz) noexcept;
#endif

    static constexpr u32 kMaxTimers = 512;   // um por passe: 50 camadas com efeitos passam de 190 (64 cortava o detalhe por etapa)

private:
    [[nodiscard]] Status create_instance(bool validation) noexcept;
    [[nodiscard]] Status pick_device() noexcept;
    [[nodiscard]] Status create_device() noexcept;
    void fill_capabilities() noexcept;
    [[nodiscard]] Status create_frames() noexcept;
    void destroy_frames() noexcept;
    [[nodiscard]] Status create_swapchain(u32 width, u32 height) noexcept;
    void destroy_swapchain() noexcept;
    [[nodiscard]] Status prepare_surface_frame() noexcept;
    [[nodiscard]] Status present_pending_image() noexcept;
    [[nodiscard]] Status create_dummies() noexcept;
    [[nodiscard]] VkPipelineLayout pipeline_layout(u64 immutableSampler, VkDescriptorSetLayout& outSet) noexcept;
    /// Identidade de `desc`; falso quando algum shader é exclusivo (sem chave).
    [[nodiscard]] bool pipeline_identity(const PipelineDesc& desc, PipelineIdentity& out) noexcept;
    /// Guarda o pipeline recém-criado no cache (se a chave estiver livre).
    [[nodiscard]] u64 publish_pipeline(PipelineObject&& p, const PipelineIdentity* identity) noexcept;
    void run_deferred(FrameContext& f) noexcept;
    void collect_timings(FrameContext& f) noexcept;
    [[nodiscard]] Status submit_immediate(void (*record)(Backend&, VkCommandBuffer, void*), void* ctx,
                                          u64 timeoutNs = 5'000'000'000ull) noexcept;
    void collect_immediate(bool deviceIdle = false) noexcept;
    [[nodiscard]] FrameContext* deferral_target() noexcept;
    void load_pipeline_cache() noexcept;
    [[nodiscard]] bool note_device_lost(VkResult r) noexcept;
    /// Dispositivo perdido com um quadro de export sem fatia na GPU: as próximas
    /// inicializações (neste processo e, pelo arquivo no cache, nas próximas
    /// aberturas) fatiam o export por passe.
    /// 1.1.4 (P1-13): `lostAtPasses` = passes por envio quando caiu (0 = quadro
    /// inteiro). Caiu com o quadro inteiro: as próximas usam 8 passes por envio
    /// (a fatia preventiva); caiu já fatiado: um passe por envio. Antes uma
    /// perda qualquer deixava o aparelho em 1 passe por envio para sempre.
    void remember_export_loss(u32 lostAtPasses = 0) noexcept;
    /// Passes por envio depois de uma perda com `lostAtPasses` por envio.
    [[nodiscard]] static constexpr u32 export_passes_after_loss(u32 lostAtPasses) noexcept {
        return lostAtPasses == 0 || lostAtPasses > 8 ? 8u : 1u;
    }
    [[nodiscard]] std::string export_split_marker_path() const;
    [[nodiscard]] std::string export_split_identity() const;
    /// Testes: esquece a perda deste processo (o arquivo no cache continua).
    static void forget_export_loss_for_tests() noexcept;

    // --- 1.0.6: guarda de travamento do driver --------------------------------
    // SIGSEGV dentro do driver (vulkan.adreno.so em vkCmdDispatch, fault 0xf0,
    // Galaxy Tab S7 FE / S20+; vulkan.sp9863a.so em vkCreateGraphicsPipelines)
    // não volta como VkResult: o processo morre e o usuário repete o mesmo
    // passo. Antes de cada chamada arriscada a chave do pipeline vai para um
    // marcador no cache; a chamada que volta limpa o marcador. Se o processo
    // morrer no meio, a próxima abertura conta a chave; com 2 mortes no mesmo
    // driver o pipeline passa a falhar com PipelineCompileFailed (o efeito sai
    // em bypass, como em qualquer pipeline recusado) em vez de matar o app.
    // Driver atualizado (outra identidade) zera a lista.
public:
    /// Pipelines bloqueados neste driver (diagnóstico e testes).
    [[nodiscard]] u32 blocked_pipeline_count() const noexcept { return static_cast<u32>(blockedKeys_.size()); }
    /// Testes: chave de guarda que `create_pipeline` usaria para `desc`.
    [[nodiscard]] u64 guard_key_for_tests(const PipelineDesc& desc) noexcept;
private:
    void load_crash_guard() noexcept;
    void close_crash_guard() noexcept;
    void guard_begin(u64 key, const char* what) noexcept;
    void guard_end() noexcept;
    [[nodiscard]] bool pipeline_blocked(u64 key) const noexcept { return key && blockedKeys_.count(key) != 0; }
    [[nodiscard]] u64 pipeline_guard_key(const PipelineDesc& desc, const PipelineIdentity* identity) const noexcept;
    void save_blocklist() noexcept;
    /// Corpo comum de `begin_frame` e `begin_offscreen_frame`; `withSurface`
    /// decide se o swapchain é adquirido.
    [[nodiscard]] Status begin_frame_impl(FrameBegin& out, bool withSurface) noexcept;
    [[nodiscard]] Status end_frame_impl(bool present) noexcept;
    [[nodiscard]] Status fail_recording(VkResult result, const char* operation) noexcept;
    friend class CommandListImpl;
    friend struct BoundedCommandsTestAccess;
    friend struct DiscardFrameTestAccess;
    friend struct SwapchainFailureTestAccess;

    InstanceDispatch instanceFunctions_{};
    DeviceDispatch deviceFunctions_{};
    BackendConfig config_{};
    GPUCapabilities caps_{};
    bool initialized_ = false;
    bool deviceLost_ = false;
    // Recording failure invalidates CPU layout tracking, but is NOT device
    // loss: older submissions must still retain their fences and resources.
    // Stop new work until shutdown/reinitialize instead of guessing layouts.
    Status recordingStatus_{};
    VkFence recoveryFence_ = VK_NULL_HANDLE;
    // Bound temporal 3D batches without changing resolution or sample count.
    // end_frame completes each primary before admitting the next GPU batch.
    // Export (quadro offscreen): com fatia, UM pass por envio. O driver
    // Qualcomm (KGSL) reseta a GPU quando um único envio passa de ~2 s, e um
    // quadro 3D pesado leva ~2 s numa Adreno 610: com 8 passes por envio o
    // export morria com VK_ERROR_DEVICE_LOST no meio (moto g52, Project 13,
    // quadro 42/300). Mas a fatia custa uma espera da CPU por passe EM TODO
    // quadro, e valia para todo aparelho: a CPU não gravava o quadro seguinte
    // enquanto a GPU trabalhava. Agora 0 (o quadro inteiro num envio) por
    // padrão; 1 só neste aparelho depois de um dispositivo perdido no export
    // (lembrado no diretório do cache) ou quando o motor mede um quadro longo
    // num driver Qualcomm (set_export_pass_split).
    u32 passesPerCommandBuffer_ = 0;
    u32 trimCountdown_ = 0;   ///< begin_frame: blocos vazios devolvidos a cada ~90 quadros, nao a cada um
    bool debugUtils_ = false;
    bool timersEnabled_ = false;
    f32 timestampPeriod_ = 1.0f;
    u64 timestampMask_ = ~0ull;

    VkInstance instance_ = VK_NULL_HANDLE;
    VkDebugUtilsMessengerEXT messenger_ = VK_NULL_HANDLE;
    VkPhysicalDevice physical_ = VK_NULL_HANDLE;
    VkDevice device_ = VK_NULL_HANDLE;
    VkQueue queue_ = VK_NULL_HANDLE;
    u32 graphicsFamily_ = 0;
    bool hasSurfaceExt_ = false;
    bool hasAhb_ = false;
    bool hasMemoryBudget_ = false;
    bool hasForeignQueue_ = false;
    bool hasYcbcr_ = false;
    bool depthResolve_ = false;      ///< VK_KHR_depth_stencil_resolve + create_renderpass2
    bool alphaToOne_ = false;        ///< recurso `alphaToOne` ligado no dispositivo
    bool fp16Shader_ = false;        ///< PC: shaderFloat16 ligado (VK_KHR_shader_float16_int8)
    bool storage16_ = false;         ///< PC: storageBuffer16BitAccess ligado
    u32 apiVersion_ = 0;
    u32 instanceApiVersion_ = VK_API_VERSION_1_0;

    MemoryAllocator allocator_;
    VkPipelineCache pipelineCache_ = VK_NULL_HANDLE;
    std::string cachePath_;
    std::string splitMarkerPath_;   ///< arquivo do dispositivo perdido no export (export_split_marker_path)
    // Guarda de travamento do driver (load_crash_guard).
    std::mutex guardMutex_;
    std::FILE* guardFile_ = nullptr;      ///< marcador aberto: chave da chamada em curso
    std::string blocklistPath_;
    struct BlockEntry { u32 crashes = 0; std::string name; };
    std::unordered_map<u64, BlockEntry> crashCounts_;   ///< por chave, neste driver
    std::unordered_map<u64, u32> blockedKeys_;          ///< crashes >= kGuardCrashesToBlock
    static constexpr u32 kGuardCrashesToBlock = 2;
    std::vector<u8> cacheHeader_;        ///< cabeçalho esperado (aparelho + versão), montado na carga
    bool pipelineCacheDirty_ = false;
    PipelineCacheInfo cacheInfo_{};

    HandlePool<Texture> textures_;
    HandlePool<Buffer> buffers_;
    HandlePool<ShaderModule> shaders_;
    HandlePool<PipelineObject> pipelines_;
    HandlePool<SamplerObject> samplers_;

    // Módulos e pipelines idênticos são UM objeto do driver, com contagem de
    // referências: o renderer do export (e o do pré-render) reaproveita o que
    // a prévia já compilou em vez de reentrar no compilador. Mesma regra de
    // acesso dos outros caches abaixo (criação/destruição serializadas pelo
    // motor). Saem no shutdown junto com o dispositivo.
    struct SharedShader {
        VkShaderModule module = VK_NULL_HANDLE;
        ShaderStage stage = ShaderStage::Fragment;
        usize bytes = 0;
        u64 check = 0;   ///< segundo hash do SPIR-V: colisão da chave não compartilha
        u32 refs = 0;
    };
    struct SharedPipeline {
        VkPipeline pipeline = VK_NULL_HANDLE;
        VkPipelineBindPoint bindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
        PipelineIdentity identity{};
        u32 refs = 0;
    };
    std::unordered_map<u64, SharedShader> sharedShaders_;
    std::unordered_map<u64, SharedPipeline> sharedPipelines_;

    // Caches
    std::unordered_map<u64, VkRenderPass> renderPasses_;          ///< (formato, load)
    /// Passes 3D (MSAA/MRT/resolve): poucas variantes — busca linear.
    std::vector<std::pair<RenderPassKey, VkRenderPass>> renderPasses3d_;
    struct Framebuffer3d {
        RenderPassKey key{};
        u64 ids[6]{};
        u32 width = 0, height = 0;
        u64 lastUsed = 0;                                         ///< quadro do último uso
        VkFramebuffer fb = VK_NULL_HANDLE;
    };
    /// Framebuffers dos passes 3D. Saem quando QUALQUER textura deles morre e,
    /// acima do teto, o menos usado (o pool devolve as mesmas texturas em outra
    /// combinação a cada quadro: sem teto as combinações só acumulavam).
    std::vector<Framebuffer3d> framebuffers3d_;
    static constexpr usize kMaxFramebuffers3d = 48;
    static constexpr usize kMaxDepthFramebuffers = 4;             ///< por textura dona
    void retire_framebuffer(VkFramebuffer fb) noexcept;
    std::unordered_map<u64, VkPipelineLayout> layouts_;           ///< por sampler imutável
    std::unordered_map<u64, VkDescriptorSetLayout> setLayouts_;
    std::unordered_map<u64, u64> ycbcrByFormat_;                  ///< formato externo → sampler
    std::unordered_map<void*, u64> importedByBuffer_;             ///< AHardwareBuffer → textura
    /// begin_frame: importação sem uso há mais que isto é soltada (0.4.5: eram
    /// 600, só no quadro múltiplo de 120). A varredura fica devida até rodar —
    /// um grafo segmentado aberto só a adia para o quadro seguinte.
    static constexpr u64 kImportIdleFrames = 90;
    static constexpr u64 kImportSweepFrames = 30;
    u64 nextImportSweepFrame_ = 0;

    u64 dummyTexture_ = 0;
    u64 dummyStorage_ = 0;
    u64 dummyBuffer_ = 0;
    VkSampler defaultSampler_ = VK_NULL_HANDLE;

    // Frames
    u32 framesInFlight_ = 2;
    FrameContext frames_[3];
    u32 frameCursor_ = 0;
    u64 frameNumber_ = 0;
    u32 externalImageScopes_ = 0;
    FrameContext* current_ = nullptr;
    struct PendingImmediate {
        VkCommandPool pool = VK_NULL_HANDLE;
        VkFence fence = VK_NULL_HANDLE;
        std::vector<DeferredRelease> deferred;
    };
    std::vector<PendingImmediate> pendingImmediate_;
    friend struct ImmediateSubmissionTestAccess;
    FrameContext* lastSubmitted_ = nullptr;
    CommandListImpl commands_;

    // Superfície
    SurfaceDesc surfaceDesc_{};
    VkSurfaceKHR surface_ = VK_NULL_HANDLE;
    VkSwapchainKHR swapchain_ = VK_NULL_HANDLE;
    VkFormat swapFormat_ = VK_FORMAT_UNDEFINED;
    VkExtent2D swapExtent_{};
    VkSurfaceTransformFlagBitsKHR swapTransform_ = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR;
    std::vector<u64> swapTextures_;
    std::vector<VkSemaphore> renderDone_;
    u32 imageIndex_ = 0;
    bool imageAcquired_ = false;
    bool imageAcquireWait_ = false; ///< this frame acquired; its semaphore must be consumed once
    bool heldImage_ = false;        ///< discarded image retained for the next surface frame
    bool presentPending_ = false;  ///< submitted render whose present wait was not enqueued
    VkSwapchainKHR leasedSwapchain_ = VK_NULL_HANDLE;
    FrameBegin leasedDisplay_{}; ///< commands/frame number are not retained
    u32 leasedImageIndex_ = 0;
    bool swapchainDirty_ = false;
    /// VK_SUBOPTIMAL_KHR visto (aquisição/apresentação). NÃO recria sozinho:
    /// begin_frame confere se a superfície mudou de verdade (ver lá).
    bool swapchainSuboptimal_ = false;
    /// `currentTransform` da superfície quando o swapchain atual nasceu.
    VkSurfaceTransformFlagBitsKHR swapCapsTransform_ = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR;
    u64 suboptimalCheckFrame_ = 0;
    u32 suboptimalIgnored_ = 0;

#if defined(AUREA_VK_HOST_PRESENT)
    static constexpr u32 kHostSlots = 6;   ///< 3 em voo + 1 sendo lido + 1 mais novo + folga
    struct HostSlot {
        enum class State : u8 { Free = 0, InFlight, Ready };
        VkBuffer buffer = VK_NULL_HANDLE;
        VkDeviceMemory memory = VK_NULL_HANDLE;
        void* mapped = nullptr;
        VkDeviceSize bytes = 0;
        bool coherent = true;
        VkFence fence = VK_NULL_HANDLE;       ///< sinaliza depois da cópia deste quadro
        State state = State::Free;
        u32 readers = 0;                      ///< UI copiando os bytes agora
        u64 serial = 0;
        u32 width = 0, height = 0;
    };
    struct HostPresent {
        std::atomic<bool> active{false};      ///< escrito sob `mutex`; lido também fora (has_surface)
        bool dirty = false;                   ///< tamanho mudou: imagens refeitas no próximo quadro
        u32 width = 0, height = 0;
        u32 imageWidth = 0, imageHeight = 0;
        u64 images[3]{};                      ///< um alvo por contexto de frame
        bool acquired = false;
        u32 imageIndex = 0;
        i32 pendingSlot = -1;                 ///< cópia gravada, fence ainda não enviado
        u64 nextSerial = 0;
        u64 delivered = 0;                    ///< último número de série entregue à UI
        u64 periodNs = 16'666'667;
        u64 nextTickNs = 0;
        i64 lastSlotNs = 0;                   ///< início da janela de vblank usada pelo último quadro
        u64 lastFrameNs = 0;                  ///< quando o último quadro começou (0 = parado)
        void* timer = nullptr;                ///< HANDLE do timer de alta resolução
        HostSlot slots[kHostSlots];
        std::mutex mutex;                     ///< estado dos slots (UI × render)
        std::condition_variable readersDone;
    };
    HostPresent host_;
    [[nodiscard]] Status attach_host_present(u32 width, u32 height) noexcept;
    void detach_host_present() noexcept;
    [[nodiscard]] Status prepare_host_images() noexcept;
    void destroy_host_slot(HostSlot& s) noexcept;
    void host_refresh_locked() noexcept;
    void host_pace() noexcept;
    void host_begin_frame(FrameContext& f, FrameBegin& out) noexcept;
    void host_record_copy(FrameContext& f) noexcept;
    void host_after_submit() noexcept;
#endif

    // Medição
    std::vector<GpuTiming> timings_;
    f32 timingTotalMs_ = 0.0f;
    bool timingsValid_ = false;
    u64 uploadBytesFrame_ = 0;
};

} // namespace aurea::vk
