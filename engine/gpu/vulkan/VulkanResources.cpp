// =============================================================================
//  Recursos: texturas, buffers, samplers, shaders, pipelines, caches de render
//  pass / framebuffer / layout, upload, leitura de volta e importação zero-copy.
// =============================================================================
#include "VulkanBackend.hpp"
#include "aurea/core/Log.hpp"

#include <algorithm>
#include <cstring>
#include <limits>

#if defined(VK_USE_PLATFORM_ANDROID_KHR)
    #include <android/hardware_buffer.h>
#endif

namespace aurea::vk {
namespace {

// Quem lê uma textura subida: o fragmento, o compute E o VÉRTICE. A malha do
// Live2D, do Puppet, da Malha e das partículas é lida no vertex shader
// (texelFetch); com a barreira só até o fragmento, a Mali/PowerVR (que roda o
// vértice adiantado, por tile) lia a textura antes da cópia: vértices com
// lixo, a figura distorcia e piscava em preto.
constexpr VkPipelineStageFlags kShaderReadStages =
    VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;

VkImageUsageFlags usage_for(const TextureDesc& d) noexcept {
    // Anexo transitório (alvo MSAA resolvido no passe, profundidade só de
    // teste): só o uso de anexo, que é o que deixa a memória ser LAZY.
    if (d.transient) {
        return VK_IMAGE_USAGE_TRANSIENT_ATTACHMENT_BIT
             | (d.is_depth() ? VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT : VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT);
    }
    VkImageUsageFlags u = 0;
    if (d.sampled)      u |= VK_IMAGE_USAGE_SAMPLED_BIT;
    if (d.is_depth()) {
        // Profundidade: anexo, e amostrada quando é mapa de sombra.
        u |= VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
        if (d.transferSrc) u |= VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
        return u;
    }
    if (d.renderTarget) u |= VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    // Mips gerados por blit: o nível de origem é lido por transferência.
    if (d.mipLevels > 1) u |= VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    if (d.storage)      u |= VK_IMAGE_USAGE_STORAGE_BIT;
    // Leitura de volta de alvo de render (testes, export) e upload de textura
    // amostrada são comuns o bastante para valerem a flag desde a criação —
    // acrescentar depois exigiria recriar a imagem.
    if (d.transferSrc || d.renderTarget) u |= VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    if (d.transferDst || d.sampled)      u |= VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    if (u == 0) u = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    return u;
}

VkSamplerAddressMode to_vk(SamplerDesc::Wrap w) noexcept {
    switch (w) {
        case SamplerDesc::Wrap::Repeat:         return VK_SAMPLER_ADDRESS_MODE_REPEAT;
        case SamplerDesc::Wrap::ClampToEdge:    return VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        case SamplerDesc::Wrap::MirroredRepeat: return VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT;
        case SamplerDesc::Wrap::ClampToBorder:  return VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
    }
    return VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
}

VkPrimitiveTopology to_vk(Topology t) noexcept {
    switch (t) {
        case Topology::TriangleList:  return VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
        case Topology::TriangleStrip: return VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP;
        case Topology::PointList:     return VK_PRIMITIVE_TOPOLOGY_POINT_LIST;
        case Topology::LineList:      return VK_PRIMITIVE_TOPOLOGY_LINE_LIST;
    }
    return VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
}

u32 texel_bytes(VkFormat f) noexcept {
    switch (f) {
        case VK_FORMAT_R8_UNORM: return 1;
        case VK_FORMAT_R8G8_UNORM: return 2;
        case VK_FORMAT_R16_UNORM: case VK_FORMAT_R16_SFLOAT: return 2;
        case VK_FORMAT_R16G16_UNORM: case VK_FORMAT_R16G16_SFLOAT: return 4;
        case VK_FORMAT_R8G8B8A8_UNORM: case VK_FORMAT_B8G8R8A8_UNORM: return 4;
        case VK_FORMAT_R32_SFLOAT: return 4;
        case VK_FORMAT_R16G16B16A16_SFLOAT: return 8;
        case VK_FORMAT_R32G32B32A32_SFLOAT: return 16;
        default: return 4;
    }
}

/// Destruição adiada: o objeto viaja num nó alocado até o fence do frame.
struct PendingTexture { Backend* backend; Texture texture; };
struct PendingBuffer { Backend* backend; Buffer buffer; };

} // namespace

void Backend::set_object_name(VkObjectType type, u64 handle, const char* name) noexcept {
    // Object labels are validation diagnostics. Some Android emulator drivers
    // advertise debug utils but crash naming non-dispatchable image handles.
    // Normal rendering must never depend on this optional diagnostic call.
    if (!caps_.validationEnabled || !debugUtils_ || !deviceFunctions_.vkSetDebugUtilsObjectNameEXT || !name || !handle) return;
    VkDebugUtilsObjectNameInfoEXT info{VK_STRUCTURE_TYPE_DEBUG_UTILS_OBJECT_NAME_INFO_EXT};
    info.objectType = type;
    info.objectHandle = handle;
    info.pObjectName = name;
    (void)deviceFunctions_.vkSetDebugUtilsObjectNameEXT(device_, &info);
}

// =============================================================================
// Texturas
// =============================================================================
Result<TextureHandle> Backend::create_texture(const TextureDesc& desc) noexcept {
    if (!device_) return Status{Errc::InvalidState, "backend nao inicializado"};
    if (!device_) return Status{Errc::InvalidState, "backend nao inicializado"};
    if (desc.width == 0 || desc.height == 0) return Status{Errc::InvalidArgument, "textura sem tamanho"};
    if (desc.width > caps_.maxTexture2D || desc.height > caps_.maxTexture2D) {
        return Status{Errc::OutOfRange, "textura maior que o limite do aparelho"};
    }

    Texture t;
    t.desc = desc;
    t.format = to_vk(desc.format);
    VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    info.imageType = VK_IMAGE_TYPE_2D;
    info.format = t.format;
    info.extent = {desc.width, desc.height, 1};
    info.mipLevels = std::max(1u, desc.mipLevels);
    info.arrayLayers = std::max(1u, desc.layers);
    const u32 samples = std::max(1u, desc.sampleCount);
    if (samples > 1 && (desc.cube || desc.mipLevels > 1 || desc.layers > 1)) {
        return Status{Errc::InvalidArgument, "textura MSAA precisa ser 2D de um nivel"};
    }
    info.samples = static_cast<VkSampleCountFlagBits>(samples);
    info.tiling = VK_IMAGE_TILING_OPTIMAL;
    info.usage = usage_for(desc);
    info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    if (desc.cube) {
        info.flags |= VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT;
        info.arrayLayers = 6;
    }
    info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    if (const Status s = check(deviceFunctions_.vkCreateImage(device_, &info, nullptr, &t.image), "vkCreateImage"); !s.ok()) return s;

    VkMemoryRequirements req{};
    deviceFunctions_.vkGetImageMemoryRequirements(device_, t.image, &req);
    // Transitório: memória LAZY (só no tile) quando o aparelho tem; alocação
    // dedicada, para o driver não precisar comprometer um bloco inteiro.
    const bool lazy = desc.transient && caps_.lazyAttachments;
    // Imagem nunca é escrita pela CPU via `mapped` (upload passa por staging):
    // em 32 bits a memória dela fica fora do espaço de endereços do processo.
    t.alloc = allocator_.allocate(req, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
                                  lazy ? VK_MEMORY_PROPERTY_LAZILY_ALLOCATED_BIT : 0, lazy, desc.debugName,
                                  /*hostPointer=*/false);
    if (!t.alloc.valid()) {
        deviceFunctions_.vkDestroyImage(device_, t.image, nullptr);
        return Status{Errc::OutOfDeviceMemory, "sem memoria para textura"};
    }
    if (const Status s = check(deviceFunctions_.vkBindImageMemory(device_, t.image, t.alloc.memory, t.alloc.offset), "vkBindImageMemory");
        !s.ok()) {
        deviceFunctions_.vkDestroyImage(device_, t.image, nullptr);
        allocator_.free(t.alloc);
        return s;
    }

    VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    vi.image = t.image;
    vi.viewType = desc.cube ? VK_IMAGE_VIEW_TYPE_CUBE
                : info.arrayLayers > 1 ? VK_IMAGE_VIEW_TYPE_2D_ARRAY : VK_IMAGE_VIEW_TYPE_2D;
    vi.format = t.format;
    vi.subresourceRange = {aspect_of(t.format), 0, info.mipLevels, 0, info.arrayLayers};
    if (const Status s = check(deviceFunctions_.vkCreateImageView(device_, &vi, nullptr, &t.view), "vkCreateImageView"); !s.ok()) {
        deviceFunctions_.vkDestroyImage(device_, t.image, nullptr);
        allocator_.free(t.alloc);
        return s;
    }
    set_object_name(VK_OBJECT_TYPE_IMAGE, reinterpret_cast<u64>(t.image), desc.debugName);
    t.lastUsedFrame = frameNumber_;
    return TextureHandle{textures_.add(std::move(t))};
}

void Backend::destroy_texture_now(Texture& t) noexcept {
    if (t.framebuffer) deviceFunctions_.vkDestroyFramebuffer(device_, t.framebuffer, nullptr);
    t.framebuffer = VK_NULL_HANDLE;
    for (Texture::DepthFramebuffer& d : t.depthFramebuffers) {
        if (d.fb) deviceFunctions_.vkDestroyFramebuffer(device_, d.fb, nullptr);
    }
    t.depthFramebuffers.clear();
    if (t.view) deviceFunctions_.vkDestroyImageView(device_, t.view, nullptr);
    if (t.ownsImage && t.image) deviceFunctions_.vkDestroyImage(device_, t.image, nullptr);
    if (t.importedMemory) deviceFunctions_.vkFreeMemory(device_, t.importedMemory, nullptr);
    allocator_.free(t.alloc);
#if defined(VK_USE_PLATFORM_ANDROID_KHR)
    if (t.nativeBuffer) AHardwareBuffer_release(static_cast<AHardwareBuffer*>(t.nativeBuffer));
#endif
    t = Texture{};
}

void Backend::destroy_texture(TextureHandle h) noexcept {
    retire_texture(h, 0);
}

void Backend::retire_texture(TextureHandle h, u64 lastUsedFrame) noexcept {
    // Pool eviction only concerns earlier frames. Attaching those releases to
    // current_ kept whole obsolete Full-HD targets alive for another ring turn.
    // Zero preserves ordinary conservative destruction for arbitrary callers.
    const bool exactFrame = lastUsedFrame && lastUsedFrame <= frameNumber_;
    FrameContext* releaseOn = nullptr;
    if (exactFrame) for (u32 i = 0; i < framesInFlight_; ++i) {
        FrameContext& frame = frames_[i];
        if (frame.frameNumber != lastUsedFrame) continue;
        if (&frame == current_) releaseOn = &frame;
        else if (frame.submitted && !deviceLost_) {
            const VkResult ready = deviceFunctions_.vkWaitForFences(device_, 1, &frame.fence, VK_TRUE, 0);
            if (ready != VK_SUCCESS && !note_device_lost(ready)) releaseOn = &frame;
        }
        break;
    }
    const auto retire = [&](void (*fn)(void*), void* context) {
        if (!exactFrame) defer_until_gpu_done(fn, context);
        else if (releaseOn) releaseOn->deferred.push_back(DeferredRelease{fn, context});
        else fn(context); // the known frame completed or its ring slot was recycled
    };
    Texture t;
    if (!textures_.remove(h.id, t)) return;
    // Framebuffers 3D (MSAA/MRT/resolve) que usavam esta textura saem junto.
    for (auto it = framebuffers3d_.begin(); it != framebuffers3d_.end();) {
        bool uses = false;
        for (u64 id : it->ids) uses = uses || id == h.id;
        if (!uses) { ++it; continue; }
        struct Node { Backend* b; VkFramebuffer fb; };
        retire([](void* p) {
            auto* n = static_cast<Node*>(p);
            n->b->device_dispatch().vkDestroyFramebuffer(n->b->device(), n->fb, nullptr);
            delete n;
        }, new Node{this, it->fb});
        it = framebuffers3d_.erase(it);
    }
    if (is_depth_format(t.format)) {
        // Framebuffers de outras texturas que usam esta profundidade: saem
        // junto (a view vai ser destruída).
        textures_.for_each([&](u64, Texture& other) {
            for (auto it = other.depthFramebuffers.begin(); it != other.depthFramebuffers.end();) {
                if (it->depth != h.id) { ++it; continue; }
                struct Node { Backend* b; VkFramebuffer fb; };
                retire([](void* p) {
                    auto* n = static_cast<Node*>(p);
                    n->b->device_dispatch().vkDestroyFramebuffer(n->b->device(), n->fb, nullptr);
                    delete n;
                }, new Node{this, it->fb});
                it = other.depthFramebuffers.erase(it);
            }
        });
    }
    if (t.external && t.nativeBuffer) importedByBuffer_.erase(t.nativeBuffer);
    auto* pending = new PendingTexture{this, std::move(t)};
    retire([](void* p) {
        auto* node = static_cast<PendingTexture*>(p);
        node->backend->destroy_texture_now(node->texture);
        delete node;
    }, pending);
}

TextureDesc Backend::texture_desc(TextureHandle h) const noexcept {
    const Texture* t = textures_.get(h.id);
    return t ? t->desc : TextureDesc{};
}

// =============================================================================
// Buffers
// =============================================================================
Result<BufferHandle> Backend::create_buffer(const BufferDesc& desc) noexcept {
    if (!device_) return Status{Errc::InvalidState, "backend nao inicializado"};
    if (desc.bytes == 0) return Status{Errc::InvalidArgument, "buffer vazio"};
    Buffer b;
    b.desc = desc;
    VkBufferCreateInfo info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    info.size = desc.bytes;
    VkBufferUsageFlags u = VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
    if (has_flag(desc.usage, BufferUsage::Uniform))  u |= VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT;
    if (has_flag(desc.usage, BufferUsage::Storage))  u |= VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
    if (has_flag(desc.usage, BufferUsage::Vertex))   u |= VK_BUFFER_USAGE_VERTEX_BUFFER_BIT;
    if (has_flag(desc.usage, BufferUsage::Index))    u |= VK_BUFFER_USAGE_INDEX_BUFFER_BIT;
    if (has_flag(desc.usage, BufferUsage::Indirect)) u |= VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT;
    info.usage = u;
    info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    if (const Status s = check(deviceFunctions_.vkCreateBuffer(device_, &info, nullptr, &b.buffer), "vkCreateBuffer"); !s.ok()) return s;

    VkMemoryRequirements req{};
    deviceFunctions_.vkGetBufferMemoryRequirements(device_, b.buffer, &req);
    VkMemoryPropertyFlags required = 0, preferred = 0;
    switch (desc.access) {
        case MemoryAccess::GpuOnly:
            required = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
            break;
        case MemoryAccess::Upload:
            required = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
            preferred = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
            break;
        case MemoryAccess::Readback:
            required = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT;
            preferred = VK_MEMORY_PROPERTY_HOST_CACHED_BIT;
            break;
    }
    b.alloc = allocator_.allocate(req, required, preferred, false, desc.debugName,
        desc.access != MemoryAccess::GpuOnly);
    if (!b.alloc.valid()) {
        deviceFunctions_.vkDestroyBuffer(device_, b.buffer, nullptr);
        return check(b.alloc.failure == VK_SUCCESS ? VK_ERROR_OUT_OF_DEVICE_MEMORY : b.alloc.failure,
            "memoria/mapeamento do buffer");
    }
    if (const Status bound = check(deviceFunctions_.vkBindBufferMemory(device_, b.buffer,
            b.alloc.memory, b.alloc.offset), "vkBindBufferMemory"); !bound.ok()) {
        deviceFunctions_.vkDestroyBuffer(device_, b.buffer, nullptr);
        allocator_.free(b.alloc);
        return bound;
    }
    set_object_name(VK_OBJECT_TYPE_BUFFER, reinterpret_cast<u64>(b.buffer), desc.debugName);
    return BufferHandle{buffers_.add(std::move(b))};
}

void Backend::destroy_buffer_now(Buffer& b) noexcept {
    if (b.buffer) deviceFunctions_.vkDestroyBuffer(device_, b.buffer, nullptr);
    allocator_.free(b.alloc);
    b = Buffer{};
}

void Backend::destroy_buffer(BufferHandle h) noexcept {
    Buffer b;
    if (!buffers_.remove(h.id, b)) return;
    auto* pending = new PendingBuffer{this, std::move(b)};
    defer_until_gpu_done([](void* p) {
        auto* node = static_cast<PendingBuffer*>(p);
        node->backend->destroy_buffer_now(node->buffer);
        delete node;
    }, pending);
}

Status Backend::write_buffer(BufferHandle dst, usize offset, const void* data, usize bytes) noexcept {
    if (!recordingStatus_.ok()) return recordingStatus_;
    Buffer* b = buffers_.get(dst.id);
    if (!b || !data) return Errc::InvalidArgument;
    if (offset + bytes > b->desc.bytes) return Errc::OutOfRange;
    if (b->alloc.mapped) {
        std::memcpy(static_cast<u8*>(b->alloc.mapped) + offset, data, bytes);
        return OkStatus;
    }
    collect_immediate();
    if (!pendingImmediate_.empty()) return Status{Errc::Timeout, "GPU ainda ocupada"};
    // Buffer só de GPU: staging + cópia, síncrono (não é caminho de frame).
    // O VkBuffer de destino é copiado ANTES de criar o staging: `create_buffer`
    // pode realocar o pool e `b` ficaria pendurado (use-after-free achado pelo
    // ASan da Fase 8 no upload de modelo 3D, Gpu.Scene3D*).
    const VkBuffer dstBuffer = b->buffer;
    b = nullptr;
    BufferDesc sd;
    sd.bytes = bytes;
    sd.usage = BufferUsage::TransferSrc;
    sd.access = MemoryAccess::Upload;
    auto staging = create_buffer(sd);
    if (!staging.ok()) return staging.status();
    Buffer* s = buffers_.get(staging->id);
    std::memcpy(s->alloc.mapped, data, bytes);
    struct Ctx { VkBuffer src; VkBuffer dst; VkDeviceSize offset; VkDeviceSize size; }
        ctx{s->buffer, dstBuffer, offset, bytes};
    const Status st = submit_immediate([](Backend& be, VkCommandBuffer cmd, void* p) {
        const Ctx* c = static_cast<const Ctx*>(p);
        VkBufferCopy region{0, c->offset, c->size};
        be.device_dispatch().vkCmdCopyBuffer(cmd, c->src, c->dst, 1, &region);
    }, &ctx);
    destroy_buffer(*staging);
    return st;
}

Status Backend::map_buffer(BufferHandle buffer, void*& outPtr) noexcept {
    outPtr = nullptr;
    Buffer* b = buffers_.get(buffer.id);
    if (!b || !b->alloc.mapped) return Errc::InvalidArgument;
    if (!(allocator_.properties().memoryTypes[b->alloc.memoryType].propertyFlags & VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)) {
        VkMappedMemoryRange r{VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE};
        r.memory = b->alloc.memory;
        r.offset = 0;
        r.size = VK_WHOLE_SIZE;
        if (const Status visible = check(deviceFunctions_.vkInvalidateMappedMemoryRanges(device_, 1, &r),
                "vkInvalidateMappedMemoryRanges"); !visible.ok()) return visible;
    }
    outPtr = b->alloc.mapped;
    return OkStatus;
}

void Backend::unmap_buffer(BufferHandle) noexcept {}

// =============================================================================
// Samplers e shaders
// =============================================================================
Result<SamplerHandle> Backend::create_sampler(const SamplerDesc& desc) noexcept {
    if (!device_) return Status{Errc::InvalidState, "backend nao inicializado"};
    VkSamplerCreateInfo info{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    info.magFilter = desc.magFilter == SamplerDesc::Filter::Linear ? VK_FILTER_LINEAR : VK_FILTER_NEAREST;
    info.minFilter = desc.minFilter == SamplerDesc::Filter::Linear ? VK_FILTER_LINEAR : VK_FILTER_NEAREST;
    info.mipmapMode = desc.mipmap == SamplerDesc::Mipmap::Linear ? VK_SAMPLER_MIPMAP_MODE_LINEAR
                                                                 : VK_SAMPLER_MIPMAP_MODE_NEAREST;
    info.addressModeU = to_vk(desc.wrapU);
    info.addressModeV = to_vk(desc.wrapV);
    info.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    info.borderColor = VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK;
    info.maxLod = VK_LOD_CLAMP_NONE;
    if (desc.compare) {
        // Mapa de sombra: 1 quando referência ≤ profundidade guardada.
        info.compareEnable = VK_TRUE;
        info.compareOp = VK_COMPARE_OP_LESS_OR_EQUAL;
        info.borderColor = VK_BORDER_COLOR_FLOAT_OPAQUE_WHITE;
    }
    if (desc.maxAnisotropy > 1.0f && caps_.maxSamplerAnisotropy > 1.0f && !desc.compare) {
        info.anisotropyEnable = VK_TRUE;
        info.maxAnisotropy = std::min(desc.maxAnisotropy, caps_.maxSamplerAnisotropy);
    }
    SamplerObject s;
    if (const Status st = check(deviceFunctions_.vkCreateSampler(device_, &info, nullptr, &s.sampler), "vkCreateSampler"); !st.ok()) return st;
    return SamplerHandle{samplers_.add(std::move(s))};
}

void Backend::destroy_sampler(SamplerHandle h) noexcept {
    SamplerObject* s = samplers_.get(h.id);
    if (!s || s->shared) return;   // sampler de vídeo externo vive no cache de formato
    SamplerObject dead;
    samplers_.remove(h.id, dead);
    struct Node { Backend* b; VkSampler s; };
    defer_until_gpu_done([](void* p) {
        auto* n = static_cast<Node*>(p);
        n->b->device_dispatch().vkDestroySampler(n->b->device(), n->s, nullptr);
        delete n;
    }, new Node{this, dead.sampler});
}

namespace {
// FNV-1a de 64 bits; `basis` diferente dá o segundo hash independente.
u64 fnv1a(const void* data, usize bytes, u64 basis) noexcept {
    const auto* p = static_cast<const u8*>(data);
    u64 h = basis;
    for (usize i = 0; i < bytes; ++i) { h ^= p[i]; h *= 0x100000001b3ull; }
    return h;
}
constexpr u64 kFnvBasis = 0xcbf29ce484222325ull;
constexpr u64 kFnvCheckBasis = 0x84222325cbf29ce4ull;
} // namespace

u64 PipelineIdentity::hash() const noexcept {
    const u64 h = fnv1a(words, count * sizeof(u64), kFnvBasis);
    return h ? h : 1;   // 0 é "exclusivo"
}

Result<ShaderHandle> Backend::create_shader(const ShaderDesc& desc) noexcept {
    if (!desc.spirv || desc.spirvBytes < 20 || desc.spirvBytes % 4 != 0) {
        return Status{Errc::InvalidArgument, "SPIR-V invalido"};
    }
    // 1.2.6: plugin instalado com o dispositivo já fechado (relato CPH2159).
    if (!device_ || !deviceFunctions_.vkCreateShaderModule) return Status{Errc::InvalidState, "GPU indisponivel"};
    // O mesmo SPIR-V no mesmo estágio é o mesmo módulo: o renderer do export
    // não passa de novo pelo parser do driver.
    u64 key = fnv1a(desc.spirv, desc.spirvBytes, kFnvBasis) ^ (static_cast<u64>(desc.stage) + 1) * 0x9e3779b97f4a7c15ull;
    if (!key) key = 1;
    const u64 contentCheck = fnv1a(desc.spirv, desc.spirvBytes, kFnvCheckBasis);
    const auto found = sharedShaders_.find(key);
    if (found != sharedShaders_.end()) {
        SharedShader& shared = found->second;
        if (shared.stage == desc.stage && shared.bytes == desc.spirvBytes && shared.check == contentCheck) {
            ShaderModule m;
            m.module = shared.module;
            m.stage = desc.stage;
            m.sharedKey = key;
            const u64 id = shaders_.add(std::move(m));
            ++shared.refs;
            return ShaderHandle{id};
        }
    }
    VkShaderModuleCreateInfo info{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    info.codeSize = desc.spirvBytes;
    info.pCode = desc.spirv;
    ShaderModule m;
    m.stage = desc.stage;
    if (const Status s = check(deviceFunctions_.vkCreateShaderModule(device_, &info, nullptr, &m.module), "vkCreateShaderModule"); !s.ok()) {
        return Status{Errc::ShaderCompileFailed, desc.debugName};
    }
    set_object_name(VK_OBJECT_TYPE_SHADER_MODULE, reinterpret_cast<u64>(m.module), desc.debugName);
    // Chave já ocupada por outro conteúdo (colisão): módulo exclusivo.
    if (found == sharedShaders_.end()) {
        sharedShaders_.emplace(key, SharedShader{m.module, desc.stage, desc.spirvBytes, contentCheck, 1});
        m.sharedKey = key;
    }
    return ShaderHandle{shaders_.add(std::move(m))};
}

Result<ShaderHandle> Backend::create_runtime_shader(const ShaderDesc& desc, std::string* error) noexcept {
    // O Vulkan consome o SPIR-V do plugin como consome o do build: o mesmo
    // caminho (e o mesmo módulo compartilhado entre os renderers).
    auto created = create_shader(desc);
    if (!created.ok() && error) *error = "o driver Vulkan recusou o SPIR-V (vkCreateShaderModule)";
    return created;
}

void Backend::destroy_shader(ShaderHandle h) noexcept {
    ShaderModule m;
    if (!shaders_.remove(h.id, m)) return;
    if (m.sharedKey) {
        const auto it = sharedShaders_.find(m.sharedKey);
        if (it != sharedShaders_.end() && it->second.module == m.module) {
            if (--it->second.refs) return;   // outro renderer ainda usa
            sharedShaders_.erase(it);
        }
    }
    // Um módulo pode ser destruído logo depois de criar os pipelines que o
    // usam: o pipeline não depende dele. Mesmo assim, adiado por simetria.
    struct Node { Backend* b; VkShaderModule m; };
    defer_until_gpu_done([](void* p) {
        auto* n = static_cast<Node*>(p);
        n->b->device_dispatch().vkDestroyShaderModule(n->b->device(), n->m, nullptr);
        delete n;
    }, new Node{this, m.module});
}

// =============================================================================
// Layout universal de pipeline (um por sampler imutável)
// =============================================================================
VkPipelineLayout Backend::pipeline_layout(u64 immutableSampler, VkDescriptorSetLayout& outSet) noexcept {
    if (auto it = layouts_.find(immutableSampler); it != layouts_.end()) {
        outSet = setLayouts_[immutableSampler];
        return it->second;
    }
    VkSampler immutable = VK_NULL_HANDLE;
    if (immutableSampler) {
        const SamplerObject* s = samplers_.get(immutableSampler);
        if (!s) return VK_NULL_HANDLE;
        immutable = s->sampler;
    }

    const VkShaderStageFlags all = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT | VK_SHADER_STAGE_COMPUTE_BIT;
    VkDescriptorSetLayoutBinding b[binding::kBindingCount]{};
    for (u32 i = 0; i < binding::kTextureSlots; ++i) {
        b[i].binding = i;
        b[i].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        b[i].descriptorCount = 1;
        // Vértice também: alvos de morph podem vir de textura.
        b[i].stageFlags = all;
    }
    if (immutable) b[0].pImmutableSamplers = &immutable;
    const u32 u = binding::kUniform;
    b[u].binding = binding::kUniform;
    b[u].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
    b[u].descriptorCount = 1;
    b[u].stageFlags = all;
    for (u32 i = 0; i < binding::kStorageImageSlots; ++i) {
        const u32 k = binding::kStorageImage0 + i;
        b[k].binding = k;
        b[k].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
        b[k].descriptorCount = 1;
        b[k].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT | VK_SHADER_STAGE_COMPUTE_BIT;
    }
    const u32 sb = binding::kStorageBuffer;
    b[sb].binding = binding::kStorageBuffer;
    b[sb].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    b[sb].descriptorCount = 1;
    b[sb].stageFlags = all;
    const u32 sb1 = binding::kStorageBuffer1;
    b[sb1].binding = binding::kStorageBuffer1;
    b[sb1].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    b[sb1].descriptorCount = 1;
    b[sb1].stageFlags = all;

    VkDescriptorSetLayoutCreateInfo si{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    si.bindingCount = binding::kBindingCount;
    si.pBindings = b;
    VkDescriptorSetLayout setLayout = VK_NULL_HANDLE;
    if (deviceFunctions_.vkCreateDescriptorSetLayout(device_, &si, nullptr, &setLayout) != VK_SUCCESS) return VK_NULL_HANDLE;

    VkPushConstantRange push{all, 0, binding::kPushConstantBytes};
    VkPipelineLayoutCreateInfo li{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    li.setLayoutCount = 1;
    li.pSetLayouts = &setLayout;
    li.pushConstantRangeCount = 1;
    li.pPushConstantRanges = &push;
    VkPipelineLayout layout = VK_NULL_HANDLE;
    if (deviceFunctions_.vkCreatePipelineLayout(device_, &li, nullptr, &layout) != VK_SUCCESS) {
        deviceFunctions_.vkDestroyDescriptorSetLayout(device_, setLayout, nullptr);
        return VK_NULL_HANDLE;
    }
    layouts_[immutableSampler] = layout;
    setLayouts_[immutableSampler] = setLayout;
    outSet = setLayout;
    return layout;
}

// =============================================================================
// Render pass e framebuffer
//
// Layout inicial e final = COLOR_ATTACHMENT_OPTIMAL: as transições de layout são
// do FrameGraph (barreiras explícitas antes e depois). As dependências externas
// cobrem o caso de dois passes seguidos escrevendo o mesmo alvo (o segundo com
// LOAD), que não troca de estado e por isso não gera barreira no grafo.
// =============================================================================
VkRenderPass Backend::render_pass(VkFormat format, LoadOp load) noexcept {
    const u64 key = static_cast<u64>(format) | (static_cast<u64>(load) << 32);
    if (auto it = renderPasses_.find(key); it != renderPasses_.end()) return it->second;

    VkAttachmentDescription a{};
    a.format = format;
    a.samples = VK_SAMPLE_COUNT_1_BIT;
    a.loadOp = load == LoadOp::Clear ? VK_ATTACHMENT_LOAD_OP_CLEAR
             : load == LoadOp::Load  ? VK_ATTACHMENT_LOAD_OP_LOAD : VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    a.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    a.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    a.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    a.initialLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    a.finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;

    VkAttachmentReference ref{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkSubpassDescription sub{};
    sub.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    sub.colorAttachmentCount = 1;
    sub.pColorAttachments = &ref;

    VkSubpassDependency deps[2]{};
    deps[0].srcSubpass = VK_SUBPASS_EXTERNAL;
    deps[0].dstSubpass = 0;
    deps[0].srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    deps[0].dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    deps[0].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    deps[0].dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    deps[1].srcSubpass = 0;
    deps[1].dstSubpass = VK_SUBPASS_EXTERNAL;
    deps[1].srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    deps[1].dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    deps[1].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    deps[1].dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;

    VkRenderPassCreateInfo info{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
    info.attachmentCount = 1;
    info.pAttachments = &a;
    info.subpassCount = 1;
    info.pSubpasses = &sub;
    info.dependencyCount = 2;
    info.pDependencies = deps;
    VkRenderPass rp = VK_NULL_HANDLE;
    if (deviceFunctions_.vkCreateRenderPass(device_, &info, nullptr, &rp) != VK_SUCCESS) return VK_NULL_HANDLE;
    renderPasses_[key] = rp;
    return rp;
}

VkRenderPass Backend::render_pass(VkFormat format, LoadOp load, VkFormat depth, LoadOp depthLoad,
                                  bool storeDepth) noexcept {
    if (depth == VK_FORMAT_UNDEFINED) return render_pass(format, load);
    const u64 key = (1ull << 63) | static_cast<u64>(format) | (static_cast<u64>(load) << 20)
                  | (static_cast<u64>(depth) << 24) | (static_cast<u64>(depthLoad) << 44)
                  | (static_cast<u64>(storeDepth) << 48);
    if (auto it = renderPasses_.find(key); it != renderPasses_.end()) return it->second;

    auto load_op = [](LoadOp l) {
        return l == LoadOp::Clear ? VK_ATTACHMENT_LOAD_OP_CLEAR
             : l == LoadOp::Load  ? VK_ATTACHMENT_LOAD_OP_LOAD : VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    };
    VkAttachmentDescription att[2]{};
    u32 count = 0;
    VkAttachmentReference colorRef{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    const bool hasColor = format != VK_FORMAT_UNDEFINED;
    if (hasColor) {
        VkAttachmentDescription& a = att[count++];
        a.format = format;
        a.samples = VK_SAMPLE_COUNT_1_BIT;
        a.loadOp = load_op(load);
        a.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        a.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        a.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        a.initialLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        a.finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    }
    VkAttachmentReference depthRef{count, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};
    {
        VkAttachmentDescription& a = att[count++];
        a.format = depth;
        a.samples = VK_SAMPLE_COUNT_1_BIT;
        a.loadOp = load_op(depthLoad);
        a.storeOp = storeDepth ? VK_ATTACHMENT_STORE_OP_STORE : VK_ATTACHMENT_STORE_OP_DONT_CARE;
        a.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        a.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        a.initialLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
        a.finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    }
    VkSubpassDescription sub{};
    sub.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    sub.colorAttachmentCount = hasColor ? 1 : 0;
    sub.pColorAttachments = hasColor ? &colorRef : nullptr;
    sub.pDepthStencilAttachment = &depthRef;

    const VkPipelineStageFlags stages = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT
                                      | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT
                                      | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
    const VkAccessFlags access = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT
                               | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT
                               | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    VkSubpassDependency deps[2]{};
    deps[0].srcSubpass = VK_SUBPASS_EXTERNAL;
    deps[0].dstSubpass = 0;
    deps[0].srcStageMask = stages;
    deps[0].dstStageMask = stages;
    deps[0].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    deps[0].dstAccessMask = access;
    deps[1].srcSubpass = 0;
    deps[1].dstSubpass = VK_SUBPASS_EXTERNAL;
    deps[1].srcStageMask = stages;
    deps[1].dstStageMask = stages;
    deps[1].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    deps[1].dstAccessMask = access;

    VkRenderPassCreateInfo info{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
    info.attachmentCount = count;
    info.pAttachments = att;
    info.subpassCount = 1;
    info.pSubpasses = &sub;
    info.dependencyCount = 2;
    info.pDependencies = deps;
    VkRenderPass rp = VK_NULL_HANDLE;
    if (deviceFunctions_.vkCreateRenderPass(device_, &info, nullptr, &rp) != VK_SUCCESS) return VK_NULL_HANDLE;
    renderPasses_[key] = rp;
    return rp;
}

namespace {
/// Abre lugar para mais um: solta o menos usado enquanto a lista estiver no
/// teto. O que já serviu neste quadro fica (o quadro ainda vai pedi-lo).
template <typename Entry, typename Retire>
void evict_oldest(std::vector<Entry>& list, usize cap, u64 frame, const Retire& retire) noexcept {
    while (list.size() >= cap) {
        const auto oldest = std::min_element(list.begin(), list.end(),
                                             [](const Entry& a, const Entry& b) { return a.lastUsed < b.lastUsed; });
        if (oldest->lastUsed >= frame) return;
        retire(oldest->fb);
        list.erase(oldest);
    }
}
} // namespace

void Backend::retire_framebuffer(VkFramebuffer fb) noexcept {
    struct Node { Backend* b; VkFramebuffer fb; };
    defer_until_gpu_done([](void* p) {
        auto* n = static_cast<Node*>(p);
        n->b->device_dispatch().vkDestroyFramebuffer(n->b->device(), n->fb, nullptr);
        delete n;
    }, new Node{this, fb});
}

VkFramebuffer Backend::framebuffer(Texture* color, Texture& depth, u64 depthId, LoadOp load, LoadOp depthLoad,
                                   bool storeDepth) noexcept {
    // O framebuffer mora na textura de cor (ou na de profundidade, num passe
    // só de profundidade), indexado pela profundidade. Os load/store ops não
    // entram: não mudam a compatibilidade do passe.
    Texture& owner = color ? *color : depth;
    for (Texture::DepthFramebuffer& d : owner.depthFramebuffers) {
        if (d.depth != depthId) continue;
        d.lastUsed = frameNumber_;
        return d.fb;
    }
    VkImageView views[2];
    u32 n = 0;
    if (color) views[n++] = color->view;
    views[n++] = depth.view;
    VkFramebufferCreateInfo info{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
    info.renderPass = render_pass(color ? color->format : VK_FORMAT_UNDEFINED, load, depth.format, depthLoad, storeDepth);
    info.attachmentCount = n;
    info.pAttachments = views;
    info.width = depth.desc.width;
    info.height = depth.desc.height;
    info.layers = 1;
    VkFramebuffer fb = VK_NULL_HANDLE;
    if (!info.renderPass || deviceFunctions_.vkCreateFramebuffer(device_, &info, nullptr, &fb) != VK_SUCCESS) return VK_NULL_HANDLE;
    evict_oldest(owner.depthFramebuffers, kMaxDepthFramebuffers, frameNumber_, [this](VkFramebuffer old) { retire_framebuffer(old); });
    owner.depthFramebuffers.push_back(Texture::DepthFramebuffer{depthId, frameNumber_, fb});
    return fb;
}

VkFramebuffer Backend::framebuffer(Texture& t, LoadOp load) noexcept {
    if (t.framebuffer) return t.framebuffer;
    VkFramebufferCreateInfo info{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
    info.renderPass = render_pass(t.format, load);
    info.attachmentCount = 1;
    info.pAttachments = &t.view;
    info.width = t.desc.width;
    info.height = t.desc.height;
    info.layers = 1;
    VkFramebuffer fb = VK_NULL_HANDLE;
    if (!info.renderPass || deviceFunctions_.vkCreateFramebuffer(device_, &info, nullptr, &fb) != VK_SUCCESS) return VK_NULL_HANDLE;
    t.framebuffer = fb;
    return fb;
}

// -----------------------------------------------------------------------------
// Passe 3D com MSAA / MRT / resolve.
//
// Anexos, nesta ordem: cor 0, [cor 1], profundidade, [resolve 0, resolve 1],
// [resolve da profundidade]. Com resolve, as cores multiamostradas NÃO são
// guardadas (STORE_OP_DONT_CARE): em GPU tile-based elas nascem e morrem no
// tile, e o que vai para a memória é só a média de 1 amostra. A profundidade
// resolvida (amostra 0) precisa do render pass 2 (VK_KHR_depth_stencil_resolve).
// -----------------------------------------------------------------------------
VkRenderPass Backend::render_pass(const RenderPassKey& k) noexcept {
    for (const auto& [key, rp] : renderPasses3d_) {
        if (key == k) return rp;
    }
    const bool depthResolve = k.depthResolve && depthResolve_ && k.depth != VK_FORMAT_UNDEFINED;
    const VkSampleCountFlagBits samples = static_cast<VkSampleCountFlagBits>(std::max(1u, k.samples));
    const bool resolve = k.resolve && samples != VK_SAMPLE_COUNT_1_BIT;
    auto load_op = [](LoadOp l) {
        return l == LoadOp::Clear ? VK_ATTACHMENT_LOAD_OP_CLEAR
             : l == LoadOp::Load  ? VK_ATTACHMENT_LOAD_OP_LOAD : VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    };
    const u32 colorCount = (k.color0 != VK_FORMAT_UNDEFINED ? 1u : 0u) + (k.color1 != VK_FORMAT_UNDEFINED ? 1u : 0u);
    const VkFormat colorFormats[2] = {k.color0, k.color1};

    // Descrições em forma "2" (superconjunto); o caminho 1 converte.
    VkAttachmentDescription2 att[6]{};
    VkAttachmentReference2 colorRefs[2]{}, resolveRefs[2]{}, depthRef{}, depthResolveRef{};
    u32 n = 0;
    for (u32 c = 0; c < colorCount; ++c) {
        VkAttachmentDescription2& a = att[n];
        a.sType = VK_STRUCTURE_TYPE_ATTACHMENT_DESCRIPTION_2;
        a.format = colorFormats[c];
        a.samples = samples;
        a.loadOp = load_op(k.load);
        a.storeOp = resolve ? VK_ATTACHMENT_STORE_OP_DONT_CARE : VK_ATTACHMENT_STORE_OP_STORE;
        a.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        a.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        a.initialLayout = a.finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        colorRefs[c] = VkAttachmentReference2{VK_STRUCTURE_TYPE_ATTACHMENT_REFERENCE_2, nullptr, n,
                                              VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT};
        ++n;
    }
    const bool hasDepth = k.depth != VK_FORMAT_UNDEFINED;
    if (hasDepth) {
        VkAttachmentDescription2& a = att[n];
        a.sType = VK_STRUCTURE_TYPE_ATTACHMENT_DESCRIPTION_2;
        a.format = k.depth;
        a.samples = samples;
        a.loadOp = load_op(k.depthLoad);
        a.storeOp = k.storeDepth ? VK_ATTACHMENT_STORE_OP_STORE : VK_ATTACHMENT_STORE_OP_DONT_CARE;
        a.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        a.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        a.initialLayout = a.finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
        depthRef = VkAttachmentReference2{VK_STRUCTURE_TYPE_ATTACHMENT_REFERENCE_2, nullptr, n,
                                          VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, VK_IMAGE_ASPECT_DEPTH_BIT};
        ++n;
    }
    if (resolve) {
        for (u32 c = 0; c < colorCount; ++c) {
            VkAttachmentDescription2& a = att[n];
            a.sType = VK_STRUCTURE_TYPE_ATTACHMENT_DESCRIPTION_2;
            a.format = colorFormats[c];
            a.samples = VK_SAMPLE_COUNT_1_BIT;
            a.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
            a.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
            a.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
            a.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
            a.initialLayout = a.finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            resolveRefs[c] = VkAttachmentReference2{VK_STRUCTURE_TYPE_ATTACHMENT_REFERENCE_2, nullptr, n,
                                                    VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT};
            ++n;
        }
    }
    if (depthResolve && resolve) {
        VkAttachmentDescription2& a = att[n];
        a.sType = VK_STRUCTURE_TYPE_ATTACHMENT_DESCRIPTION_2;
        a.format = k.depth;
        a.samples = VK_SAMPLE_COUNT_1_BIT;
        a.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        a.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        a.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        a.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        a.initialLayout = a.finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
        depthResolveRef = VkAttachmentReference2{VK_STRUCTURE_TYPE_ATTACHMENT_REFERENCE_2, nullptr, n,
                                                 VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, VK_IMAGE_ASPECT_DEPTH_BIT};
        ++n;
    }

    const VkPipelineStageFlags stages = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT
                                      | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT
                                      | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
    const VkAccessFlags access = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT
                               | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT
                               | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    const VkAccessFlags writes = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;

    VkRenderPass rp = VK_NULL_HANDLE;
    if (depthResolve && resolve) {
        VkSubpassDescriptionDepthStencilResolve dsr{VK_STRUCTURE_TYPE_SUBPASS_DESCRIPTION_DEPTH_STENCIL_RESOLVE};
        dsr.depthResolveMode = VK_RESOLVE_MODE_SAMPLE_ZERO_BIT;
        dsr.stencilResolveMode = VK_RESOLVE_MODE_NONE;
        dsr.pDepthStencilResolveAttachment = &depthResolveRef;
        VkSubpassDescription2 sub{VK_STRUCTURE_TYPE_SUBPASS_DESCRIPTION_2};
        sub.pNext = &dsr;
        sub.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
        sub.colorAttachmentCount = colorCount;
        sub.pColorAttachments = colorCount ? colorRefs : nullptr;
        sub.pResolveAttachments = colorCount ? resolveRefs : nullptr;
        sub.pDepthStencilAttachment = &depthRef;
        VkSubpassDependency2 deps[2]{};
        for (VkSubpassDependency2& d : deps) {
            d.sType = VK_STRUCTURE_TYPE_SUBPASS_DEPENDENCY_2;
            d.srcStageMask = d.dstStageMask = stages;
            d.srcAccessMask = writes;
            d.dstAccessMask = access;
        }
        deps[0].srcSubpass = VK_SUBPASS_EXTERNAL;
        deps[0].dstSubpass = 0;
        deps[1].srcSubpass = 0;
        deps[1].dstSubpass = VK_SUBPASS_EXTERNAL;
        VkRenderPassCreateInfo2 info{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO_2};
        info.attachmentCount = n;
        info.pAttachments = att;
        info.subpassCount = 1;
        info.pSubpasses = &sub;
        info.dependencyCount = 2;
        info.pDependencies = deps;
        if (!deviceFunctions_.vkCreateRenderPass2KHR || deviceFunctions_.vkCreateRenderPass2KHR(device_, &info, nullptr, &rp) != VK_SUCCESS) return VK_NULL_HANDLE;
    } else {
        VkAttachmentDescription a1[6]{};
        for (u32 i = 0; i < n; ++i) {
            a1[i].format = att[i].format;
            a1[i].samples = att[i].samples;
            a1[i].loadOp = att[i].loadOp;
            a1[i].storeOp = att[i].storeOp;
            a1[i].stencilLoadOp = att[i].stencilLoadOp;
            a1[i].stencilStoreOp = att[i].stencilStoreOp;
            a1[i].initialLayout = att[i].initialLayout;
            a1[i].finalLayout = att[i].finalLayout;
        }
        VkAttachmentReference c1[2]{}, r1[2]{};
        for (u32 c = 0; c < colorCount; ++c) {
            c1[c] = VkAttachmentReference{colorRefs[c].attachment, colorRefs[c].layout};
            r1[c] = VkAttachmentReference{resolveRefs[c].attachment, resolveRefs[c].layout};
        }
        const VkAttachmentReference d1{depthRef.attachment, depthRef.layout};
        VkSubpassDescription sub{};
        sub.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
        sub.colorAttachmentCount = colorCount;
        sub.pColorAttachments = colorCount ? c1 : nullptr;
        sub.pResolveAttachments = resolve && colorCount ? r1 : nullptr;
        sub.pDepthStencilAttachment = hasDepth ? &d1 : nullptr;
        VkSubpassDependency deps[2]{};
        for (VkSubpassDependency& d : deps) {
            d.srcStageMask = d.dstStageMask = stages;
            d.srcAccessMask = writes;
            d.dstAccessMask = access;
        }
        deps[0].srcSubpass = VK_SUBPASS_EXTERNAL;
        deps[0].dstSubpass = 0;
        deps[1].srcSubpass = 0;
        deps[1].dstSubpass = VK_SUBPASS_EXTERNAL;
        VkRenderPassCreateInfo info{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
        info.attachmentCount = n;
        info.pAttachments = a1;
        info.subpassCount = 1;
        info.pSubpasses = &sub;
        info.dependencyCount = 2;
        info.pDependencies = deps;
        if (deviceFunctions_.vkCreateRenderPass(device_, &info, nullptr, &rp) != VK_SUCCESS) return VK_NULL_HANDLE;
    }
    renderPasses3d_.emplace_back(k, rp);
    return rp;
}

VkFramebuffer Backend::framebuffer(const RenderPassKey& k, const u64 ids[6], VkImageView views[6], u32 width,
                                   u32 height) noexcept {
    // Os load/store ops não mudam a compatibilidade: um framebuffer por
    // conjunto de alvos, não um por combinação de load/store.
    RenderPassKey shape = k;
    shape.load = shape.depthLoad = LoadOp::Clear;
    shape.storeDepth = false;
    for (Framebuffer3d& f : framebuffers3d_) {
        if (!(f.key == shape) || f.width != width || f.height != height || !std::equal(ids, ids + 6, f.ids)) continue;
        f.lastUsed = frameNumber_;
        return f.fb;
    }
    VkImageView packed[6];
    u32 n = 0;
    for (u32 i = 0; i < 6; ++i) {
        if (ids[i]) packed[n++] = views[i];
    }
    VkFramebufferCreateInfo info{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
    info.renderPass = render_pass(k);
    info.attachmentCount = n;
    info.pAttachments = packed;
    info.width = width;
    info.height = height;
    info.layers = 1;
    VkFramebuffer fb = VK_NULL_HANDLE;
    if (!info.renderPass || deviceFunctions_.vkCreateFramebuffer(device_, &info, nullptr, &fb) != VK_SUCCESS) return VK_NULL_HANDLE;
    evict_oldest(framebuffers3d_, kMaxFramebuffers3d, frameNumber_, [this](VkFramebuffer old) { retire_framebuffer(old); });
    Framebuffer3d entry;
    entry.key = shape;
    entry.lastUsed = frameNumber_;
    std::copy(ids, ids + 6, entry.ids);
    entry.width = width;
    entry.height = height;
    entry.fb = fb;
    framebuffers3d_.push_back(entry);
    return fb;
}

// =============================================================================
// Pipelines
// =============================================================================
bool Backend::pipeline_identity(const PipelineDesc& desc, PipelineIdentity& out) noexcept {
    out = PipelineIdentity{};
    const auto content = [&](ShaderHandle h, u64& key) {
        const ShaderModule* m = shaders_.get(h.id);
        key = m ? m->sharedKey : 0;
        return key != 0;
    };
    u64 vertex = 0, fragment = 0, compute = 0;
    if (desc.isCompute) {
        if (!content(desc.computeShader, compute)) return false;
    } else if (!content(desc.vertexShader, vertex) || !content(desc.fragmentShader, fragment)) {
        return false;
    }
    // O layout vem do sampler imutável (mesmo id = mesmo layout em cache).
    out.push(desc.isCompute ? 1u : 0u);
    out.push(vertex); out.push(fragment); out.push(compute);
    out.push(desc.immutableSampler0.id);
    if (desc.isCompute) return true;
    const auto bits = [](f32 v) { u32 b = 0; std::memcpy(&b, &v, sizeof b); return static_cast<u64>(b); };
    out.push(static_cast<u64>(desc.blendEnabled) | static_cast<u64>(desc.blend) << 8
             | static_cast<u64>(desc.topology) << 16 | static_cast<u64>(desc.alphaToCoverage) << 24
             | static_cast<u64>(desc.hasColor1) << 32 | static_cast<u64>(desc.hasDepth) << 40
             | static_cast<u64>(desc.depthOnly) << 48 | static_cast<u64>(desc.frontFaceCCW) << 56);
    out.push(static_cast<u64>(desc.colorFormat) | static_cast<u64>(desc.colorFormat1) << 16
             | static_cast<u64>(desc.depthFormat) << 32 | static_cast<u64>(desc.cull) << 48);
    out.push(desc.sampleCount);
    out.push(static_cast<u64>(desc.depth.test) | static_cast<u64>(desc.depth.write) << 8
             | static_cast<u64>(desc.depth.compare) << 16);
    out.push(bits(desc.depth.biasConstant) | bits(desc.depth.biasSlope) << 32);
    const VertexLayout& vl = desc.vertexLayout;
    out.push(static_cast<u64>(vl.attributeCount) | static_cast<u64>(vl.bindingCount) << 32);
    for (u32 i = 0; i < vl.attributeCount && i < VertexLayout::kMaxAttributes; ++i) {
        out.push(static_cast<u64>(vl.attributes[i].location) | static_cast<u64>(vl.attributes[i].binding) << 32);
        out.push(static_cast<u64>(vl.attributes[i].format) | static_cast<u64>(vl.attributes[i].offset) << 32);
    }
    for (u32 b = 0; b < vl.bindingCount && b < VertexLayout::kMaxBindings; ++b)
        out.push(static_cast<u64>(vl.bindings[b].stride) | static_cast<u64>(vl.bindings[b].perInstance) << 32);
    return out.count < PipelineIdentity::kMaxWords;   // nunca truncar a identidade
}

u64 Backend::publish_pipeline(PipelineObject&& p, const PipelineIdentity* identity) noexcept {
    if (identity) {
        const u64 key = identity->hash();
        // Chave já ocupada por outra identidade (colisão): pipeline exclusivo.
        if (sharedPipelines_.find(key) == sharedPipelines_.end()) {
            sharedPipelines_.emplace(key, SharedPipeline{p.pipeline, p.bindPoint, *identity, 1});
            p.sharedKey = key;
        }
    }
    return pipelines_.add(std::move(p));
}

u64 Backend::pipeline_guard_key(const PipelineDesc& desc, const PipelineIdentity* identity) const noexcept {
    // Estável entre aberturas: a identidade usa o hash do SPIR-V (não ids de
    // handle). Sem identidade (shader exclusivo), o nome + tipo.
    u64 key = 0;
    if (identity) {
        key = identity->hash();
    } else if (desc.debugName && *desc.debugName) {
        key = 1469598103934665603ull;
        for (const char* s = desc.debugName; *s; ++s) key = (key ^ static_cast<u8>(*s)) * 1099511628211ull;
        key ^= desc.isCompute ? 0x9e3779b97f4a7c15ull : 0x7f4a7c159e3779b9ull;
    }
    return key;
}

u64 Backend::guard_key_for_tests(const PipelineDesc& desc) noexcept {
    PipelineIdentity identity;
    const bool shareable = pipeline_identity(desc, identity);
    return pipeline_guard_key(desc, shareable ? &identity : nullptr);
}

Result<PipelineHandle> Backend::create_pipeline(const PipelineDesc& desc) noexcept {
    PipelineObject p;
    p.layout = pipeline_layout(desc.immutableSampler0.id, p.setLayout);
    if (!p.layout) return Status{Errc::PipelineCompileFailed, "layout de pipeline"};

    // A mesma identidade já compilada (por outro renderer): o mesmo VkPipeline,
    // sem passar pelo compilador do driver.
    PipelineIdentity identity;
    const bool shareable = pipeline_identity(desc, identity);
    // 1.0.6: este pipeline já derrubou o driver deste aparelho (guarda de
    // travamento): falha como pipeline recusado, sem entrar no driver.
    p.guardKey = pipeline_guard_key(desc, shareable ? &identity : nullptr);
    if (desc.debugName) std::snprintf(p.guardName, sizeof(p.guardName), "%s", desc.debugName);
    if (pipeline_blocked(p.guardKey)) {
        return Status{Errc::PipelineCompileFailed, "pipeline bloqueado: travou o driver deste aparelho"};
    }
    if (shareable) {
        const auto it = sharedPipelines_.find(identity.hash());
        if (it != sharedPipelines_.end() && it->second.identity == identity) {
            p.pipeline = it->second.pipeline;
            p.bindPoint = it->second.bindPoint;
            p.sharedKey = it->first;
            const u64 id = pipelines_.add(std::move(p));
            ++it->second.refs;
            return PipelineHandle{id};
        }
    }

    if (desc.isCompute) {
        const ShaderModule* cs = shaders_.get(desc.computeShader.id);
        if (!cs) return Status{Errc::InvalidArgument, "shader de compute ausente"};
        VkComputePipelineCreateInfo info{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
        info.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
        info.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
        info.stage.module = cs->module;
        info.stage.pName = "main";
        info.layout = p.layout;
        guard_begin(p.guardKey, desc.debugName);
        const VkResult made = deviceFunctions_.vkCreateComputePipelines(device_, pipelineCache_, 1, &info, nullptr, &p.pipeline);
        guard_end();
        // Driver que devolve VK_SUCCESS sem objeto: o pipeline nulo amarrado
        // derrubaria o vkCmdDispatch depois. Trata como recusado.
        if (made != VK_SUCCESS || p.pipeline == VK_NULL_HANDLE) {
            if (made == VK_SUCCESS) AUREA_LOG_ERROR("vulkan: '%s' compilou sem objeto (VK_SUCCESS nulo)", desc.debugName ? desc.debugName : "?");
            return Status{Errc::PipelineCompileFailed, desc.debugName};
        }
        pipelineCacheDirty_ = true;
        p.bindPoint = VK_PIPELINE_BIND_POINT_COMPUTE;
        set_object_name(VK_OBJECT_TYPE_PIPELINE, reinterpret_cast<u64>(p.pipeline), desc.debugName);
        return PipelineHandle{publish_pipeline(std::move(p), shareable ? &identity : nullptr)};
    }

    const ShaderModule* vs = shaders_.get(desc.vertexShader.id);
    const ShaderModule* fs = shaders_.get(desc.fragmentShader.id);
    if (!vs || !fs) return Status{Errc::InvalidArgument, "shader grafico ausente"};

    VkPipelineShaderStageCreateInfo stages[2]{};
    stages[0].sType = stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
    stages[0].module = vs->module;
    stages[0].pName = "main";
    stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    stages[1].module = fs->module;
    stages[1].pName = "main";

    VkPipelineVertexInputStateCreateInfo vertexInput{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    VkVertexInputAttributeDescription attrs[VertexLayout::kMaxAttributes]{};
    VkVertexInputBindingDescription binds[VertexLayout::kMaxBindings]{};
    const VertexLayout& vl = desc.vertexLayout;
    for (u32 i = 0; i < vl.attributeCount; ++i) {
        attrs[i].location = vl.attributes[i].location;
        attrs[i].binding = vl.attributes[i].binding;
        attrs[i].format = to_vk(vl.attributes[i].format);
        attrs[i].offset = vl.attributes[i].offset;
    }
    u32 bindCount = 0;
    for (u32 b = 0; b < vl.bindingCount; ++b) {
        if (vl.bindings[b].stride == 0) continue;
        binds[bindCount].binding = b;
        binds[bindCount].stride = vl.bindings[b].stride;
        binds[bindCount].inputRate = vl.bindings[b].perInstance ? VK_VERTEX_INPUT_RATE_INSTANCE : VK_VERTEX_INPUT_RATE_VERTEX;
        ++bindCount;
    }
    vertexInput.vertexAttributeDescriptionCount = vl.attributeCount;
    vertexInput.pVertexAttributeDescriptions = attrs;
    vertexInput.vertexBindingDescriptionCount = bindCount;
    vertexInput.pVertexBindingDescriptions = binds;
    VkPipelineDepthStencilStateCreateInfo depthState{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
    depthState.depthTestEnable = desc.depth.test ? VK_TRUE : VK_FALSE;
    depthState.depthWriteEnable = desc.depth.write ? VK_TRUE : VK_FALSE;
    depthState.depthCompareOp = to_vk(desc.depth.compare);
    VkPipelineInputAssemblyStateCreateInfo assembly{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
    assembly.topology = to_vk(desc.topology);
    VkPipelineViewportStateCreateInfo viewport{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
    viewport.viewportCount = 1;
    viewport.scissorCount = 1;
    VkPipelineRasterizationStateCreateInfo raster{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
    raster.polygonMode = VK_POLYGON_MODE_FILL;
    raster.cullMode = desc.cull == CullMode::Back ? VK_CULL_MODE_BACK_BIT
                    : desc.cull == CullMode::Front ? VK_CULL_MODE_FRONT_BIT : VK_CULL_MODE_NONE;
    raster.frontFace = desc.frontFaceCCW ? VK_FRONT_FACE_COUNTER_CLOCKWISE : VK_FRONT_FACE_CLOCKWISE;
    if (desc.depth.biasConstant != 0.0f || desc.depth.biasSlope != 0.0f) {
        raster.depthBiasEnable = VK_TRUE;
        raster.depthBiasConstantFactor = desc.depth.biasConstant;
        raster.depthBiasSlopeFactor = desc.depth.biasSlope;
    }
    raster.lineWidth = 1.0f;
    VkPipelineMultisampleStateCreateInfo multisample{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
    const u32 samples = std::max(1u, desc.sampleCount);
    multisample.rasterizationSamples = static_cast<VkSampleCountFlagBits>(samples);
    // Recorte por cobertura: só com MSAA, e só com alpha-to-one (senão o alfa
    // guardado seria a própria cobertura, e a borda sairia com alfa²).
    if (samples > 1 && desc.alphaToCoverage && alphaToOne_) {
        multisample.alphaToCoverageEnable = VK_TRUE;
        multisample.alphaToOneEnable = VK_TRUE;
    }

    // Alvos PRÉ-MULTIPLICADOS: Normal = src + dst*(1-srcA); Add = src + dst.
    VkPipelineColorBlendAttachmentState blend{};
    blend.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT
                         | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
    if (desc.blendEnabled) {
        blend.blendEnable = VK_TRUE;
        blend.srcColorBlendFactor = VK_BLEND_FACTOR_ONE;
        blend.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
        blend.colorBlendOp = VK_BLEND_OP_ADD;
        blend.alphaBlendOp = VK_BLEND_OP_ADD;
        if (desc.blend == BlendMode::Add) {
            blend.dstColorBlendFactor = VK_BLEND_FACTOR_ONE;
            blend.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
        } else if (desc.blend == BlendMode::Lighten || desc.blend == BlendMode::Darken) {
            // Máximo/mínimo por canal (o operador do Eco, AE 2026); os fatores
            // não entram nas operações MAX/MIN.
            blend.colorBlendOp = blend.alphaBlendOp = desc.blend == BlendMode::Lighten ? VK_BLEND_OP_MAX : VK_BLEND_OP_MIN;
            blend.dstColorBlendFactor = VK_BLEND_FACTOR_ONE;
            blend.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
        } else if (desc.blend == BlendMode::Screen) {
            // Tela pré-multiplicada: s + d·(1 − s) por canal; alfa = "sobre".
            blend.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_COLOR;
            blend.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
        } else {
            blend.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
            blend.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
        }
    }
    // MRT: o mesmo blend nos dois alvos (sem precisar de independentBlend).
    const VkPipelineColorBlendAttachmentState blends[2] = {blend, blend};
    const bool mrt = desc.hasColor1 && !desc.depthOnly;
    VkPipelineColorBlendStateCreateInfo blendState{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
    blendState.attachmentCount = desc.depthOnly ? 0 : (mrt ? 2 : 1);
    blendState.pAttachments = desc.depthOnly ? nullptr : blends;

    const VkDynamicState dyn[2] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo dynamic{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
    dynamic.dynamicStateCount = 2;
    dynamic.pDynamicStates = dyn;

    VkGraphicsPipelineCreateInfo info{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
    info.stageCount = 2;
    info.pStages = stages;
    info.pVertexInputState = &vertexInput;
    info.pInputAssemblyState = &assembly;
    info.pViewportState = &viewport;
    info.pRasterizationState = &raster;
    info.pMultisampleState = &multisample;
    info.pColorBlendState = &blendState;
    info.pDepthStencilState = desc.hasDepth ? &depthState : nullptr;
    info.pDynamicState = &dynamic;
    info.layout = p.layout;
    // Qualquer render pass com o mesmo formato é compatível: o load op não
    // entra na compatibilidade, então um pipeline serve para CLEAR, LOAD e
    // DONT_CARE.
    if (samples > 1 || mrt) {
        // Passe 3D com MSAA/MRT. Com um subpasso só, o resolve não entra na
        // compatibilidade: o mesmo pipeline serve ao passe com e sem resolve.
        RenderPassKey rk;
        rk.color0 = desc.depthOnly ? VK_FORMAT_UNDEFINED : to_vk(desc.colorFormat);
        rk.color1 = mrt ? to_vk(desc.colorFormat1) : VK_FORMAT_UNDEFINED;
        rk.depth = desc.hasDepth ? to_vk(desc.depthFormat) : VK_FORMAT_UNDEFINED;
        rk.samples = samples;
        rk.load = rk.depthLoad = LoadOp::Load;
        rk.storeDepth = true;
        info.renderPass = render_pass(rk);
    } else {
        info.renderPass = desc.hasDepth
                        ? render_pass(desc.depthOnly ? VK_FORMAT_UNDEFINED : to_vk(desc.colorFormat), LoadOp::Load,
                                      to_vk(desc.depthFormat), LoadOp::Load, true)
                        : render_pass(to_vk(desc.colorFormat), LoadOp::Load);
    }
    info.subpass = 0;
    if (!info.renderPass) return Status{Errc::PipelineCompileFailed, "render pass"};
    guard_begin(p.guardKey, desc.debugName);
    const VkResult made = deviceFunctions_.vkCreateGraphicsPipelines(device_, pipelineCache_, 1, &info, nullptr, &p.pipeline);
    guard_end();
    if (made != VK_SUCCESS || p.pipeline == VK_NULL_HANDLE) {
        if (made == VK_SUCCESS) AUREA_LOG_ERROR("vulkan: '%s' compilou sem objeto (VK_SUCCESS nulo)", desc.debugName ? desc.debugName : "?");
        return Status{Errc::PipelineCompileFailed, desc.debugName};
    }
    pipelineCacheDirty_ = true;
    p.bindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    set_object_name(VK_OBJECT_TYPE_PIPELINE, reinterpret_cast<u64>(p.pipeline), desc.debugName);
    return PipelineHandle{publish_pipeline(std::move(p), shareable ? &identity : nullptr)};
}

void Backend::destroy_pipeline(PipelineHandle h) noexcept {
    PipelineObject p;
    if (!pipelines_.remove(h.id, p)) return;
    if (p.sharedKey) {
        const auto it = sharedPipelines_.find(p.sharedKey);
        if (it != sharedPipelines_.end() && it->second.pipeline == p.pipeline) {
            if (--it->second.refs) return;   // outro renderer ainda usa
            sharedPipelines_.erase(it);
        }
    }
    struct Node { Backend* b; VkPipeline p; };
    defer_until_gpu_done([](void* ptr) {
        auto* n = static_cast<Node*>(ptr);
        n->b->device_dispatch().vkDestroyPipeline(n->b->device(), n->p, nullptr);
        delete n;
    }, new Node{this, p.pipeline});
}

// =============================================================================
// Upload e leitura de volta
// =============================================================================
Status Backend::upload_texture(TextureHandle dst, const void* data, u32 bytesPerRow) noexcept {
    if (!recordingStatus_.ok()) return recordingStatus_;
    Texture* t = textures_.get(dst.id);
    if (!t || !data) return Errc::InvalidArgument;
    const u32 bpp = texel_bytes(t->format);
    const u32 w = t->desc.width, h = t->desc.height;
    const u32 rowBytes = w * bpp;
    const u32 pitch = bytesPerRow ? bytesPerRow : rowBytes;
    if (pitch < rowBytes || pitch % bpp != 0) return Status{Errc::InvalidArgument, "passo de linha invalido"};
    const VkDeviceSize total = static_cast<VkDeviceSize>(rowBytes) * h;

    auto record = [&](VkCommandBuffer cmd, VkBuffer src, VkDeviceSize offset) {
        transition(cmd, *t, ResourceState::TransferDst, true);
        VkBufferImageCopy region{};
        region.bufferOffset = offset;
        region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        region.imageExtent = {w, h, 1};
        deviceFunctions_.vkCmdCopyBufferToImage(cmd, src, t->image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
        // Fica pronta para amostrar: quem sobe textura (LUT, imagem, plano de
        // vídeo) a lê em seguida num passe, fora do FrameGraph.
        transition(cmd, *t, ResourceState::ShaderRead, false);
    };

    if (current_ && !commands_.in_render_pass()) {
        // Frame aberto: vai para o anel de staging do frame e a cópia entra na
        // lista ANTES dos passes que leem a textura.
        VkBuffer buf = VK_NULL_HANDLE;
        VkDeviceSize off = 0;
        void* ptr = nullptr;
        if (!current_->staging.allocate(total, 16, buf, off, ptr)) return Errc::OutOfMemory;
        const u8* src = static_cast<const u8*>(data);
        u8* d = static_cast<u8*>(ptr);
        if (pitch == rowBytes) std::memcpy(d, src, total);
        else for (u32 y = 0; y < h; ++y) std::memcpy(d + static_cast<usize>(y) * rowBytes, src + static_cast<usize>(y) * pitch, rowBytes);
        record(current_->cmd, buf, off);
        uploadBytesFrame_ += total;
        return OkStatus;
    }

    // Reject before allocating staging: a timed-out queue must not accumulate
    // unused buffers on every retry while its earlier fence is still pending.
    collect_immediate();
    if (!pendingImmediate_.empty()) return Status{Errc::Timeout, "GPU ainda ocupada"};
    // Fora de frame: staging próprio, submissão e espera.
    BufferDesc sd;
    sd.bytes = total;
    sd.usage = BufferUsage::TransferSrc;
    sd.access = MemoryAccess::Upload;
    auto staging = create_buffer(sd);
    if (!staging.ok()) return staging.status();
    Buffer* s = buffers_.get(staging->id);
    const u8* src = static_cast<const u8*>(data);
    u8* d = static_cast<u8*>(s->alloc.mapped);
    for (u32 y = 0; y < h; ++y) std::memcpy(d + static_cast<usize>(y) * rowBytes, src + static_cast<usize>(y) * pitch, rowBytes);
    struct Ctx { decltype(record)* rec; VkBuffer buf; } ctx{&record, s->buffer};
    const Status st = submit_immediate([](Backend& be, VkCommandBuffer cmd, void* p) {
        auto* c = static_cast<Ctx*>(p);
        (*c->rec)(cmd, c->buf, 0);
    }, &ctx);
    destroy_buffer(*staging);
    return st;
}

Status Backend::upload_texture_level(TextureHandle dst, u32 mipLevel, u32 layer, const void* data,
                                     usize bytes) noexcept {
    if (!recordingStatus_.ok()) return recordingStatus_;
    Texture* t = textures_.get(dst.id);
    if (!t || !data || bytes == 0) return Errc::InvalidArgument;
    const u32 levels = std::max(1u, t->desc.mipLevels);
    const u32 layers = t->desc.cube ? 6u : std::max(1u, t->desc.layers);
    if (mipLevel >= levels || layer >= layers) return Status{Errc::OutOfRange, "mip/camada fora da textura"};
    const u32 w = std::max(1u, t->desc.width >> mipLevel);
    const u32 h = std::max(1u, t->desc.height >> mipLevel);
    const bool block = is_block_compressed(t->desc.format);
    const usize expected = block ? static_cast<usize>((w + 3) / 4) * ((h + 3) / 4) * 16
                                 : static_cast<usize>(w) * h * t->desc.bytes_per_pixel();
    if (bytes < expected) return Status{Errc::InvalidArgument, "dados menores que o nivel"};

    struct Ctx { Backend* be; Texture* t; VkBuffer buf; VkDeviceSize off; u32 mip, layer, w, h; } ctx{};
    auto record = [](Backend& be, VkCommandBuffer cmd, void* p) {
        auto* c = static_cast<Ctx*>(p);
        // Barreira só do subrecurso: os outros níveis mantêm o conteúdo.
        VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        b.srcAccessMask = 0;
        b.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        b.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        b.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        b.image = c->t->image;
        b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, c->mip, 1, c->layer, 1};
        be.device_dispatch().vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0,
                             nullptr, 1, &b);
        VkBufferImageCopy region{};
        region.bufferOffset = c->off;
        region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, c->mip, c->layer, 1};
        region.imageExtent = {c->w, c->h, 1};
        be.device_dispatch().vkCmdCopyBufferToImage(cmd, c->buf, c->t->image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
        b.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        b.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        b.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        b.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        be.device_dispatch().vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, kShaderReadStages, 0, 0, nullptr,
                             0, nullptr, 1, &b);
        c->t->layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        c->t->state = ResourceState::ShaderRead;
        (void)be;
    };
    if (current_ && !commands_.in_render_pass()
        && expected <= 4ull * 1024 * 1024
        && current_->staging.used() <= 4ull * 1024 * 1024 - expected) {
        // HDR faces are often prepared while export is recording a frame.
        // Keep their copies in that frame; waiting on a separate submission
        // stalls behind older GPU work and is unnecessary. The staging ring
        // remains owned until this frame's fence. Large cold HDR uploads use
        // temporary staging below, avoiding a permanently enlarged frame ring.
        VkBuffer buffer = VK_NULL_HANDLE;
        VkDeviceSize offset = 0;
        void* mapped = nullptr;
        if (!current_->staging.allocate(expected, 16, buffer, offset, mapped)) return Errc::OutOfMemory;
        std::memcpy(mapped, data, expected);
        ctx = Ctx{this, t, buffer, offset, mipLevel, layer, w, h};
        record(*this, current_->cmd, &ctx);
        uploadBytesFrame_ += expected;
        return OkStatus;
    }
    // Frame commands can follow the pending submission on the same queue.
    // Only immediate uploads need backpressure before temporary allocation.
    if (!current_ || commands_.in_render_pass()) {
        collect_immediate();
        if (!pendingImmediate_.empty()) return Status{Errc::Timeout, "GPU ainda ocupada"};
    }
    // Outside a frame, the caller needs a completed upload.
    BufferDesc sd;
    sd.bytes = expected;
    sd.usage = BufferUsage::TransferSrc;
    sd.access = MemoryAccess::Upload;
    auto staging = create_buffer(sd);
    if (!staging.ok()) return staging.status();
    Buffer* s = buffers_.get(staging->id);
    std::memcpy(s->alloc.mapped, data, expected);
    ctx = Ctx{this, t, s->buffer, 0, mipLevel, layer, w, h};
    if (current_ && !commands_.in_render_pass()) {
        record(*this, current_->cmd, &ctx);
        uploadBytesFrame_ += expected;
        destroy_buffer(*staging); // retires with this frame, not immediately
        return OkStatus;
    }
    const Status st = submit_immediate(record, &ctx);
    destroy_buffer(*staging);
    return st;
}

Status Backend::generate_mipmaps(TextureHandle texture) noexcept {
    if (!recordingStatus_.ok()) return recordingStatus_;
    Texture* t = textures_.get(texture.id);
    if (!t) return Errc::InvalidArgument;
    const u32 levels = std::max(1u, t->desc.mipLevels);
    if (levels <= 1) return OkStatus;
    if (is_block_compressed(t->desc.format)) return Status{Errc::NotSupported, "mips de textura comprimida vem do arquivo"};
    VkFormatProperties fp{};
    instanceFunctions_.vkGetPhysicalDeviceFormatProperties(physical_, t->format, &fp);
    if (!(fp.optimalTilingFeatures & VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT)
        || !(fp.optimalTilingFeatures & VK_FORMAT_FEATURE_BLIT_SRC_BIT)
        || !(fp.optimalTilingFeatures & VK_FORMAT_FEATURE_BLIT_DST_BIT)) {
        return Status{Errc::NotSupported, "formato sem blit linear"};
    }
    struct Ctx { Texture* t; u32 levels; u32 layers; } ctx{t, levels, t->desc.cube ? 6u : std::max(1u, t->desc.layers)};
    const auto record = [](Backend& be, VkCommandBuffer cmd, void* p) {
        auto* c = static_cast<Ctx*>(p);
        Texture& tx = *c->t;
        auto barrier = [&](u32 mip, VkImageLayout from, VkImageLayout to, VkAccessFlags src, VkAccessFlags dst,
                           VkPipelineStageFlags s0, VkPipelineStageFlags s1) {
            VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
            b.srcAccessMask = src;
            b.dstAccessMask = dst;
            b.oldLayout = from;
            b.newLayout = to;
            b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            b.image = tx.image;
            b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, mip, 1, 0, c->layers};
            be.device_dispatch().vkCmdPipelineBarrier(cmd, s0, s1, 0, 0, nullptr, 0, nullptr, 1, &b);
        };
        // Nível 0 vem de amostragem (subido antes); vira origem de blit.
        barrier(0, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                VK_ACCESS_SHADER_READ_BIT, VK_ACCESS_TRANSFER_READ_BIT, kShaderReadStages,
                VK_PIPELINE_STAGE_TRANSFER_BIT);
        i32 w = static_cast<i32>(tx.desc.width), h = static_cast<i32>(tx.desc.height);
        for (u32 m = 1; m < c->levels; ++m) {
            const i32 nw = std::max(1, w / 2), nh = std::max(1, h / 2);
            barrier(m, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0, VK_ACCESS_TRANSFER_WRITE_BIT,
                    VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
            VkImageBlit blit{};
            blit.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, m - 1, 0, c->layers};
            blit.srcOffsets[1] = {w, h, 1};
            blit.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, m, 0, c->layers};
            blit.dstOffsets[1] = {nw, nh, 1};
            be.device_dispatch().vkCmdBlitImage(cmd, tx.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, tx.image,
                           VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit, VK_FILTER_LINEAR);
            barrier(m, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                    VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                    VK_PIPELINE_STAGE_TRANSFER_BIT);
            w = nw;
            h = nh;
        }
        for (u32 m = 0; m < c->levels; ++m) {
            barrier(m, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                    VK_ACCESS_TRANSFER_READ_BIT, VK_ACCESS_SHADER_READ_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                    kShaderReadStages);
        }
        tx.layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        tx.state = ResourceState::ShaderRead;
    };
    if (current_ && !commands_.in_render_pass()) {
        record(*this, current_->cmd, &ctx);
        return OkStatus;
    }
    return submit_immediate(record, &ctx);
}

Status Backend::read_texture(TextureHandle src, void* outData, u32 bytesPerRow) noexcept {
    if (!recordingStatus_.ok()) return recordingStatus_;
    Texture* t = textures_.get(src.id);
    if (!t || !outData) return Errc::InvalidArgument;
    if (t->desc.is_depth() || is_block_compressed(t->desc.format) || t->desc.sampleCount != 1
        || t->desc.depth != 1 || !(usage_for(t->desc) & VK_IMAGE_USAGE_TRANSFER_SRC_BIT))
        return Status{Errc::UnsupportedFormat, "Vulkan texture is not a readable color target"};
    const u32 bpp = texel_bytes(t->format);
    const u32 w = t->desc.width, h = t->desc.height;
    const u32 rowBytes = w * bpp;
    const u32 pitch = bytesPerRow ? bytesPerRow : rowBytes;
    if (pitch < rowBytes || static_cast<u64>(h) * pitch > std::numeric_limits<usize>::max())
        return Status{Errc::OutOfRange, "Vulkan readback stride"};
    const VkDeviceSize total = static_cast<VkDeviceSize>(rowBytes) * h;

    collect_immediate();
    if (!pendingImmediate_.empty()) return Status{Errc::Timeout, "GPU ainda ocupada"};
    BufferDesc rd;
    rd.bytes = total;
    rd.usage = BufferUsage::TransferDst;
    rd.access = MemoryAccess::Readback;
    auto readback = create_buffer(rd);
    if (!readback.ok()) return readback.status();
    Buffer* b = buffers_.get(readback->id);

    struct Ctx { Texture* t; VkBuffer buf; u32 w, h; } ctx{t, b->buffer, w, h};
    Status st = submit_immediate([](Backend& be, VkCommandBuffer cmd, void* p) {
        auto* c = static_cast<Ctx*>(p);
        const ResourceState before = c->t->state;
        be.transition(cmd, *c->t, ResourceState::TransferSrc, false);
        VkBufferImageCopy region{};
        region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        region.imageExtent = {c->w, c->h, 1};
        be.device_dispatch().vkCmdCopyImageToBuffer(cmd, c->t->image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, c->buf, 1, &region);
        VkBufferMemoryBarrier visible{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER};
        visible.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        visible.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
        visible.srcQueueFamilyIndex = visible.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        visible.buffer = c->buf;
        visible.size = VK_WHOLE_SIZE;
        be.device_dispatch().vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
            VK_PIPELINE_STAGE_HOST_BIT, 0, 0, nullptr, 1, &visible, 0, nullptr);
        if (before != ResourceState::Undefined) be.transition(cmd, *c->t, before, false);
    }, &ctx);
    if (st.ok()) {
        void* mapped = nullptr;
        st = map_buffer(*readback, mapped);
        if (st.ok()) {
            for (u32 y = 0; y < h; ++y) {
                std::memcpy(static_cast<u8*>(outData) + static_cast<usize>(y) * pitch,
                            static_cast<const u8*>(mapped) + static_cast<usize>(y) * rowBytes, rowBytes);
            }
        }
    }
    destroy_buffer(*readback);
    return st;
}

Status Backend::submit_immediate(void (*record)(Backend&, VkCommandBuffer, void*), void* ctx,
                                  u64 timeoutNs) noexcept {
    if (!recordingStatus_.ok()) return recordingStatus_;
    if (!device_ || deviceLost_) return Errc::DeviceLost;
    collect_immediate();
    // Do not pile more work onto a queue whose previous bounded upload has
    // not completed. A later frame or wait polls the real fence again.
    if (!pendingImmediate_.empty()) return Status{Errc::Timeout, "GPU ainda ocupada"};
    VkCommandPoolCreateInfo pi{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    pi.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
    pi.queueFamilyIndex = graphicsFamily_;
    VkCommandPool pool = VK_NULL_HANDLE;
    if (const Status s = check(deviceFunctions_.vkCreateCommandPool(device_, &pi, nullptr, &pool), "vkCreateCommandPool"); !s.ok()) return s;
    VkCommandBufferAllocateInfo ai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    ai.commandPool = pool;
    ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    ai.commandBufferCount = 1;
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    if (const VkResult r = deviceFunctions_.vkAllocateCommandBuffers(device_, &ai, &cmd); r != VK_SUCCESS) {
        deviceFunctions_.vkDestroyCommandPool(device_, pool, nullptr);
        return check(r, "vkAllocateCommandBuffers imediato");
    }
    VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    if (const VkResult r = deviceFunctions_.vkBeginCommandBuffer(cmd, &bi); r != VK_SUCCESS) {
        deviceFunctions_.vkDestroyCommandPool(device_, pool, nullptr);
        return check(r, "vkBeginCommandBuffer imediato");
    }
    record(*this, cmd, ctx);
    if (const VkResult r = deviceFunctions_.vkEndCommandBuffer(cmd); r != VK_SUCCESS) {
        deviceFunctions_.vkDestroyCommandPool(device_, pool, nullptr);
        return check(r, "vkEndCommandBuffer imediato");
    }

    VkFenceCreateInfo fi{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    VkFence fence = VK_NULL_HANDLE;
    if (const VkResult r = deviceFunctions_.vkCreateFence(device_, &fi, nullptr, &fence); r != VK_SUCCESS) {
        deviceFunctions_.vkDestroyCommandPool(device_, pool, nullptr);
        return check(r, "vkCreateFence imediato");
    }
    VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    si.commandBufferCount = 1;
    si.pCommandBuffers = &cmd;
    VkResult r = deviceFunctions_.vkQueueSubmit(queue_, 1, &si, fence);
    const bool submitted = r == VK_SUCCESS;
    if (submitted) r = deviceFunctions_.vkWaitForFences(device_, 1, &fence, VK_TRUE, timeoutNs);
    (void)note_device_lost(r);
    if (submitted && r != VK_SUCCESS && !deviceLost_) {
        // Timeout is not cancellation: the command buffer and every staging
        // resource it references must survive until its own fence completes.
        pendingImmediate_.push_back(PendingImmediate{pool, fence, {}});
    } else {
        deviceFunctions_.vkDestroyFence(device_, fence, nullptr);
        deviceFunctions_.vkDestroyCommandPool(device_, pool, nullptr);
    }
    return check(r, "submissao imediata");
}

void Backend::collect_immediate(bool deviceIdle) noexcept {
    for (usize i = 0; i < pendingImmediate_.size();) {
        auto& submission = pendingImmediate_[i];
        if (!deviceIdle && !deviceLost_
            && deviceFunctions_.vkWaitForFences(device_, 1, &submission.fence, VK_TRUE, 0) != VK_SUCCESS) {
            ++i;
            continue;
        }
        auto releases = std::move(submission.deferred);
        deviceFunctions_.vkDestroyFence(device_, submission.fence, nullptr);
        deviceFunctions_.vkDestroyCommandPool(device_, submission.pool, nullptr);
        pendingImmediate_.erase(pendingImmediate_.begin() + static_cast<std::ptrdiff_t>(i));
        for (const auto& release : releases) if (release.fn) release.fn(release.ctx);
    }
}

// =============================================================================
// Zero-copy: AHardwareBuffer do MediaCodec → VkImage amostrável
// =============================================================================
Result<ExternalTexture> Backend::import_external_image(const ExternalImageDesc& img) noexcept {
    if (!recordingStatus_.ok()) return recordingStatus_;
#if defined(VK_USE_PLATFORM_ANDROID_KHR)
    // A conversão YCbCr só é exigida para buffer YUV; o RGBA8 do caminho GL do
    // driver (AndroidVideoPath.hpp) só precisa da importação de AHardwareBuffer.
    if (!hasAhb_) return Status{Errc::UnsupportedFeature, "aparelho sem importacao de AHardwareBuffer"};
    auto* ahb = static_cast<AHardwareBuffer*>(img.nativeHandle);
    if (!ahb) return Status{Errc::InvalidArgument, "buffer nulo"};

    const u64 colorKey = static_cast<u64>(img.matrix) | (img.fullRange ? 4ull : 0ull);

    // O ImageReader recicla um conjunto fixo de buffers: a importação é feita
    // uma vez por buffer e reaproveitada. Em regime, importar custa zero.
    if (auto it = importedByBuffer_.find(ahb); it != importedByBuffer_.end()) {
        Texture* cached = textures_.get(it->second);
        if (cached && cached->colorKey != colorKey) {
            // A cor do vídeo mudou (formato de saída novo): a view carrega a
            // conversão antiga e precisa ser refeita.
            destroy_texture(TextureHandle{it->second});
            cached = nullptr;
        }
        if (Texture* t = cached) {
            t->lastUsedFrame = frameNumber_;
            // A temporal sample can import the same native buffer again after
            // its first pass acquired it. Preserve that recorded ownership and
            // layout; only a new frame needs another foreign-queue acquisition.
            if (!t->acquiredThisFrame) {
                t->state = ResourceState::Undefined;
                t->layout = VK_IMAGE_LAYOUT_UNDEFINED;
            }
            const SamplerObject* s = samplers_.get(t->ycbcrSampler);
            ExternalTexture out;
            out.texture = TextureHandle{it->second};
            out.sampler = SamplerHandle{t->ycbcrSampler};
            out.formatKey = s ? reinterpret_cast<u64>(s->conversion) : 0;
            out.rgb = t->externalRgb;
            return out;
        }
        importedByBuffer_.erase(ahb);
    }

    VkAndroidHardwareBufferFormatPropertiesANDROID fmt{VK_STRUCTURE_TYPE_ANDROID_HARDWARE_BUFFER_FORMAT_PROPERTIES_ANDROID};
    VkAndroidHardwareBufferPropertiesANDROID props{VK_STRUCTURE_TYPE_ANDROID_HARDWARE_BUFFER_PROPERTIES_ANDROID};
    props.pNext = &fmt;
    if (const Status s = check(deviceFunctions_.vkGetAndroidHardwareBufferPropertiesANDROID(device_, ahb, &props),
                               "vkGetAndroidHardwareBufferPropertiesANDROID"); !s.ok()) {
        return s;
    }
    const bool externalFormat = fmt.format == VK_FORMAT_UNDEFINED;
    const u64 formatKey = (externalFormat ? fmt.externalFormat : (static_cast<u64>(fmt.format) | (1ull << 63)))
                        ^ (colorKey * 0x9E3779B97F4A7C15ull);
    // YCbCr de verdade: um formato multi-plano conhecido, ou um formato externo
    // para o qual o driver sugere um modelo YCbCr. Um formato RGB comum (ou um
    // externo com sugestão RGB_IDENTITY) já traz a cor convertida.
    const bool ycbcrFormat = fmt.format >= VK_FORMAT_G8B8G8R8_422_UNORM
                          && fmt.format <= VK_FORMAT_G16_B16_R16_3PLANE_444_UNORM;
    const bool rgbContent = externalFormat
        ? fmt.suggestedYcbcrModel == VK_SAMPLER_YCBCR_MODEL_CONVERSION_RGB_IDENTITY
        : !ycbcrFormat;
    const bool needsConversion = externalFormat || ycbcrFormat;
    if (needsConversion && !hasYcbcr_) return Status{Errc::UnsupportedFeature, "buffer YUV sem conversao YCbCr"};

    // Conversão YCbCr por (formato, matriz, faixa). A matriz e a faixa são as
    // DO ARQUIVO, não a sugestão do driver: o gralloc de muitos aparelhos (e o
    // do emulador) sugere BT.601 cheio para qualquer vídeo. O modelo
    // RGB_IDENTITY com a conta no shader seria mais puro, mas há drivers que o
    // ignoram e convertem assim mesmo — a cor sairia convertida duas vezes.
    // Curva de transferência, primárias e tone map continuam no shader.
    u64 samplerId = 0;
    if (auto it = ycbcrByFormat_.find(formatKey); it != ycbcrByFormat_.end()) {
        samplerId = it->second;
    } else if (!needsConversion) {
        // RGB comum: sampler linear sem conversão (conversão YCbCr só é válida
        // para formatos YCbCr ou externos).
        AUREA_LOG_INFO("ahb: formato RGB %d (sem conversao YCbCr)", static_cast<int>(fmt.format));
        SamplerObject so;
        so.shared = true;
        VkSamplerCreateInfo si{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
        si.magFilter = si.minFilter = VK_FILTER_LINEAR;
        si.addressModeU = si.addressModeV = si.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        si.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
        si.maxLod = 0.0f;
        if (const Status s = check(deviceFunctions_.vkCreateSampler(device_, &si, nullptr, &so.sampler), "vkCreateSampler(ahb rgb)"); !s.ok()) {
            return s;
        }
        samplerId = samplers_.add(std::move(so));
        ycbcrByFormat_[formatKey] = samplerId;
    } else {
        AUREA_LOG_INFO("ahb: formato %d externo %llu modelo sugerido %d faixa %d features 0x%x%s",
                       static_cast<int>(fmt.format), static_cast<unsigned long long>(fmt.externalFormat),
                       static_cast<int>(fmt.suggestedYcbcrModel), static_cast<int>(fmt.suggestedYcbcrRange),
                       static_cast<unsigned>(fmt.formatFeatures), rgbContent ? " (conteudo RGB)" : "");
        VkExternalFormatANDROID ext{VK_STRUCTURE_TYPE_EXTERNAL_FORMAT_ANDROID};
        ext.externalFormat = externalFormat ? fmt.externalFormat : 0;
        const bool linear = (fmt.formatFeatures & VK_FORMAT_FEATURE_SAMPLED_IMAGE_YCBCR_CONVERSION_LINEAR_FILTER_BIT) != 0;
        VkSamplerYcbcrConversionCreateInfo ci{VK_STRUCTURE_TYPE_SAMPLER_YCBCR_CONVERSION_CREATE_INFO};
        ci.pNext = externalFormat ? &ext : nullptr;
        ci.format = fmt.format;
        switch (img.matrix) {
            case YCbCrMatrix::BT601:  ci.ycbcrModel = VK_SAMPLER_YCBCR_MODEL_CONVERSION_YCBCR_601; break;
            case YCbCrMatrix::BT2020: ci.ycbcrModel = VK_SAMPLER_YCBCR_MODEL_CONVERSION_YCBCR_2020; break;
            default:                  ci.ycbcrModel = VK_SAMPLER_YCBCR_MODEL_CONVERSION_YCBCR_709; break;
        }
        // Buffer que já é RGB (externo com sugestão RGB_IDENTITY): sem matriz.
        if (rgbContent) ci.ycbcrModel = VK_SAMPLER_YCBCR_MODEL_CONVERSION_RGB_IDENTITY;
        ci.ycbcrRange = img.fullRange || rgbContent ? VK_SAMPLER_YCBCR_RANGE_ITU_FULL : VK_SAMPLER_YCBCR_RANGE_ITU_NARROW;
        ci.components = fmt.samplerYcbcrConversionComponents;
        ci.xChromaOffset = fmt.suggestedXChromaOffset;
        ci.yChromaOffset = fmt.suggestedYChromaOffset;
        ci.chromaFilter = linear ? VK_FILTER_LINEAR : VK_FILTER_NEAREST;
        ci.forceExplicitReconstruction = VK_FALSE;
        SamplerObject so;
        so.shared = true;
        if (const Status s = check(deviceFunctions_.vkCreateSamplerYcbcrConversion(device_, &ci, nullptr, &so.conversion),
                                   "vkCreateSamplerYcbcrConversion"); !s.ok()) {
            return s;
        }
        VkSamplerYcbcrConversionInfo convInfo{VK_STRUCTURE_TYPE_SAMPLER_YCBCR_CONVERSION_INFO};
        convInfo.conversion = so.conversion;
        VkSamplerCreateInfo si{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
        si.pNext = &convInfo;
        si.magFilter = si.minFilter = ci.chromaFilter;
        si.addressModeU = si.addressModeV = si.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        si.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
        si.maxLod = 0.0f;
        if (const Status s = check(deviceFunctions_.vkCreateSampler(device_, &si, nullptr, &so.sampler), "vkCreateSampler(ycbcr)"); !s.ok()) {
            deviceFunctions_.vkDestroySamplerYcbcrConversion(device_, so.conversion, nullptr);
            return s;
        }
        samplerId = samplers_.add(std::move(so));
        ycbcrByFormat_[formatKey] = samplerId;
    }
    const SamplerObject* conv = samplers_.get(samplerId);

    AHardwareBuffer_Desc ad{};
    AHardwareBuffer_describe(ahb, &ad);

    Texture t;
    t.external = true;
    t.format = fmt.format;
    t.desc.width = ad.width;
    t.desc.height = ad.height;
    t.desc.format = SurfaceFormat::RGBA8;
    t.desc.sampled = true;
    t.ycbcrSampler = samplerId;
    t.nativeBuffer = ahb;
    t.externalRgb = true;
    t.colorKey = colorKey;

    VkExternalFormatANDROID extFmt{VK_STRUCTURE_TYPE_EXTERNAL_FORMAT_ANDROID};
    extFmt.externalFormat = externalFormat ? fmt.externalFormat : 0;
    VkExternalMemoryImageCreateInfo extMem{VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO};
    extMem.pNext = &extFmt;
    extMem.handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_ANDROID_HARDWARE_BUFFER_BIT_ANDROID;
    VkImageCreateInfo ii{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ii.pNext = &extMem;
    ii.imageType = VK_IMAGE_TYPE_2D;
    ii.format = fmt.format;
    ii.extent = {ad.width, ad.height, 1};
    ii.mipLevels = 1;
    ii.arrayLayers = 1;
    ii.samples = VK_SAMPLE_COUNT_1_BIT;
    ii.tiling = VK_IMAGE_TILING_OPTIMAL;
    ii.usage = VK_IMAGE_USAGE_SAMPLED_BIT;
    ii.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    ii.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    if (const Status s = check(deviceFunctions_.vkCreateImage(device_, &ii, nullptr, &t.image), "vkCreateImage(ahb)"); !s.ok()) return s;

    VkImportAndroidHardwareBufferInfoANDROID imp{VK_STRUCTURE_TYPE_IMPORT_ANDROID_HARDWARE_BUFFER_INFO_ANDROID};
    imp.buffer = ahb;
    VkMemoryDedicatedAllocateInfo dedicated{VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO};
    dedicated.image = t.image;
    imp.pNext = &dedicated;
    VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    ai.pNext = &imp;
    ai.allocationSize = props.allocationSize;
    ai.memoryTypeIndex = 0;
    while (ai.memoryTypeIndex < 32 && !(props.memoryTypeBits & (1u << ai.memoryTypeIndex))) ++ai.memoryTypeIndex;
    if (const Status s = check(deviceFunctions_.vkAllocateMemory(device_, &ai, nullptr, &t.importedMemory), "vkAllocateMemory(ahb)"); !s.ok()) {
        deviceFunctions_.vkDestroyImage(device_, t.image, nullptr);
        return s;
    }
    if (const Status s = check(deviceFunctions_.vkBindImageMemory(device_, t.image, t.importedMemory, 0), "vkBindImageMemory(ahb)"); !s.ok()) {
        deviceFunctions_.vkFreeMemory(device_, t.importedMemory, nullptr);
        deviceFunctions_.vkDestroyImage(device_, t.image, nullptr);
        return s;
    }

    VkSamplerYcbcrConversionInfo convInfo{VK_STRUCTURE_TYPE_SAMPLER_YCBCR_CONVERSION_INFO};
    convInfo.conversion = conv->conversion;
    VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    vi.pNext = conv->conversion ? &convInfo : nullptr;
    vi.image = t.image;
    vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
    vi.format = fmt.format;
    vi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    if (const Status s = check(deviceFunctions_.vkCreateImageView(device_, &vi, nullptr, &t.view), "vkCreateImageView(ahb)"); !s.ok()) {
        deviceFunctions_.vkFreeMemory(device_, t.importedMemory, nullptr);
        deviceFunctions_.vkDestroyImage(device_, t.image, nullptr);
        return s;
    }
    // A importação segura o buffer enquanto estiver no cache: o ImageReader
    // pode soltá-lo, mas a VkImage continua válida até sairmos daqui.
    AHardwareBuffer_acquire(ahb);
    t.lastUsedFrame = frameNumber_;
    const u64 id = textures_.add(std::move(t));
    importedByBuffer_[ahb] = id;

    ExternalTexture out;
    out.texture = TextureHandle{id};
    out.sampler = SamplerHandle{samplerId};
    out.formatKey = conv->conversion ? reinterpret_cast<u64>(conv->conversion) : formatKey;
    out.rgb = true;
    return out;
#else
    (void)img;
    return Status{Errc::NotSupported, "importacao de imagem externa so existe no Android"};
#endif
}

// =============================================================================
// Export direto (surface-direct): alvo de render com memória de AHardwareBuffer
// =============================================================================
Result<TextureHandle> Backend::create_shared_render_target(u32 width, u32 height, void** nativeBuffer) noexcept {
    if (nativeBuffer) *nativeBuffer = nullptr;
#if defined(VK_USE_PLATFORM_ANDROID_KHR)
    if (!recordingStatus_.ok()) return recordingStatus_;
    if (!hasAhb_) return Status{Errc::UnsupportedFeature, "aparelho sem importacao de AHardwareBuffer"};
    if (!device_ || !nativeBuffer || !width || !height) return Status{Errc::InvalidArgument, "alvo compartilhado invalido"};
    AHardwareBuffer_Desc ad{};
    ad.width = width;
    ad.height = height;
    ad.layers = 1;
    ad.format = AHARDWAREBUFFER_FORMAT_R8G8B8A8_UNORM;
    ad.usage = AHARDWAREBUFFER_USAGE_GPU_COLOR_OUTPUT | AHARDWAREBUFFER_USAGE_GPU_SAMPLED_IMAGE;
    AHardwareBuffer* ahb = nullptr;
    if (AHardwareBuffer_allocate(&ad, &ahb) != 0 || !ahb)
        return Status{Errc::OutOfDeviceMemory, "AHardwareBuffer do export nao foi alocado"};
    VkAndroidHardwareBufferFormatPropertiesANDROID fmt{VK_STRUCTURE_TYPE_ANDROID_HARDWARE_BUFFER_FORMAT_PROPERTIES_ANDROID};
    VkAndroidHardwareBufferPropertiesANDROID props{VK_STRUCTURE_TYPE_ANDROID_HARDWARE_BUFFER_PROPERTIES_ANDROID};
    props.pNext = &fmt;
    if (const Status s = check(deviceFunctions_.vkGetAndroidHardwareBufferPropertiesANDROID(device_, ahb, &props),
                               "vkGetAndroidHardwareBufferPropertiesANDROID(export)"); !s.ok()) {
        AHardwareBuffer_release(ahb);
        return s;
    }
    if (fmt.format != VK_FORMAT_R8G8B8A8_UNORM) {
        AHardwareBuffer_release(ahb);
        return Status{Errc::UnsupportedFormat, "AHardwareBuffer RGBA8 sem formato Vulkan equivalente"};
    }
    Texture t;
    t.desc.width = width;
    t.desc.height = height;
    t.desc.format = SurfaceFormat::RGBA8;
    t.desc.sampled = true;
    t.desc.renderTarget = true;
    t.desc.debugName = "export-rgb-direto";
    t.format = VK_FORMAT_R8G8B8A8_UNORM;
    VkExternalMemoryImageCreateInfo extMem{VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO};
    extMem.handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_ANDROID_HARDWARE_BUFFER_BIT_ANDROID;
    VkImageCreateInfo ii{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ii.pNext = &extMem;
    ii.imageType = VK_IMAGE_TYPE_2D;
    ii.format = t.format;
    ii.extent = {width, height, 1};
    ii.mipLevels = 1;
    ii.arrayLayers = 1;
    ii.samples = VK_SAMPLE_COUNT_1_BIT;
    ii.tiling = VK_IMAGE_TILING_OPTIMAL;
    ii.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    ii.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    ii.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    Status made = check(deviceFunctions_.vkCreateImage(device_, &ii, nullptr, &t.image), "vkCreateImage(export ahb)");
    if (made.ok()) {
        VkImportAndroidHardwareBufferInfoANDROID imp{VK_STRUCTURE_TYPE_IMPORT_ANDROID_HARDWARE_BUFFER_INFO_ANDROID};
        imp.buffer = ahb;
        VkMemoryDedicatedAllocateInfo dedicated{VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO};
        dedicated.image = t.image;
        imp.pNext = &dedicated;
        VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        ai.pNext = &imp;
        ai.allocationSize = props.allocationSize;
        ai.memoryTypeIndex = 0;
        while (ai.memoryTypeIndex < 32 && !(props.memoryTypeBits & (1u << ai.memoryTypeIndex))) ++ai.memoryTypeIndex;
        made = ai.memoryTypeIndex < 32
            ? check(deviceFunctions_.vkAllocateMemory(device_, &ai, nullptr, &t.importedMemory), "vkAllocateMemory(export ahb)")
            : Status{Errc::UnsupportedFeature, "AHardwareBuffer do export sem tipo de memoria"};
    }
    if (made.ok())
        made = check(deviceFunctions_.vkBindImageMemory(device_, t.image, t.importedMemory, 0), "vkBindImageMemory(export ahb)");
    if (made.ok()) {
        VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        vi.image = t.image;
        vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
        vi.format = t.format;
        vi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        made = check(deviceFunctions_.vkCreateImageView(device_, &vi, nullptr, &t.view), "vkCreateImageView(export ahb)");
    }
    if (!made.ok()) {
        if (t.view) deviceFunctions_.vkDestroyImageView(device_, t.view, nullptr);
        if (t.importedMemory) deviceFunctions_.vkFreeMemory(device_, t.importedMemory, nullptr);
        if (t.image) deviceFunctions_.vkDestroyImage(device_, t.image, nullptr);
        AHardwareBuffer_release(ahb);
        return made;
    }
    // A textura é a dona da referência: destroy_texture_now a solta depois do
    // fence. O alimentador GLES do encoder segura a própria (acquire).
    t.nativeBuffer = ahb;
    t.lastUsedFrame = frameNumber_;
    *nativeBuffer = ahb;
    return TextureHandle{textures_.add(std::move(t))};
#else
    (void)width; (void)height;
    return Status{Errc::NotSupported, "alvo compartilhado com o encoder so no Android"};
#endif
}

void Backend::release_external_image(TextureHandle imported) noexcept { destroy_texture(imported); }

u32 Backend::trim_external_images() noexcept {
    // Native imports do not appear in the allocator's ordinary texture budget.
    // They still own an AHardwareBuffer reference and its full backing storage.
    // Called between frames; removing the lookup never releases a submitted
    // reader early because retirement is tied to that import's last GPU frame.
    if (current_) return 0;
    std::vector<std::pair<u64, u64>> imports;
    imports.reserve(importedByBuffer_.size());
    for (const auto& [buffer, id] : importedByBuffer_) {
        const Texture* t = textures_.get(id);
        if (t) imports.emplace_back(id, t->lastUsedFrame);
    }
    for (const auto& [id, frame] : imports) retire_texture(TextureHandle{id}, frame);
    return static_cast<u32>(imports.size());
}

} // namespace aurea::vk
