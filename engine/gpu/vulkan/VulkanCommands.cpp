// =============================================================================
//  Frame, lista de comandos, barreiras, descritores, medição e destruição adiada.
// =============================================================================
#include "VulkanBackend.hpp"
#include "aurea/core/Log.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstring>

namespace aurea::vk {
namespace {

struct StateInfo {
    VkImageLayout layout;
    VkPipelineStageFlags stage;
    VkAccessFlags access;
    bool write;
};

StateInfo state_info(ResourceState s) noexcept {
    switch (s) {
        case ResourceState::Undefined:
            return {VK_IMAGE_LAYOUT_UNDEFINED, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, 0, false};
        case ResourceState::ShaderRead:
            return {VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                    VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                    VK_ACCESS_SHADER_READ_BIT, false};
        case ResourceState::ColorAttachment:
            return {VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                    VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, true};
        case ResourceState::StorageWrite:
            return {VK_IMAGE_LAYOUT_GENERAL,
                    VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                    VK_ACCESS_SHADER_WRITE_BIT, true};
        case ResourceState::StorageReadWrite:
            return {VK_IMAGE_LAYOUT_GENERAL,
                    VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                    VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT, true};
        case ResourceState::TransferSrc:
            return {VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_PIPELINE_STAGE_TRANSFER_BIT,
                    VK_ACCESS_TRANSFER_READ_BIT, false};
        case ResourceState::TransferDst:
            return {VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_PIPELINE_STAGE_TRANSFER_BIT,
                    VK_ACCESS_TRANSFER_WRITE_BIT, true};
        case ResourceState::Present:
            return {VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, false};
        case ResourceState::DepthAttachment:
            return {VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
                    VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
                    VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT, true};
    }
    return {VK_IMAGE_LAYOUT_UNDEFINED, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, 0, false};
}

u32 foreign_family(bool hasForeign) noexcept {
    return hasForeign ? VK_QUEUE_FAMILY_FOREIGN_EXT : VK_QUEUE_FAMILY_EXTERNAL;
}

/// Handle do Vulkan como palavra da chave (ponteiro em 64 bits, inteiro em 32).
template <class H> [[nodiscard]] u64 handle_word(H h) noexcept { return (u64)h; }

} // namespace

// =============================================================================
// Barreira mínima a partir do estado rastreado
// =============================================================================
void Backend::transition(VkCommandBuffer cmd, Texture& t, ResourceState newState, bool discard) noexcept {
    if (t.state == newState && !discard) {
        // Mesmo estado de só-leitura: nada a fazer. Mesmo estado de escrita
        // (storage → storage): ainda precisa ordenar escrita-depois-de-escrita.
        if (!state_info(newState).write || newState == ResourceState::ColorAttachment
            || newState == ResourceState::DepthAttachment) return;
    }
    const StateInfo from = state_info(t.state);
    const StateInfo to = state_info(newState);

    VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    b.srcAccessMask = from.access & (VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT
                                     | VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT);
    b.dstAccessMask = to.access;
    b.oldLayout = discard ? VK_IMAGE_LAYOUT_UNDEFINED : t.layout;
    b.newLayout = to.layout;
    b.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = t.image;
    b.subresourceRange = {aspect_of(t.format), 0, VK_REMAINING_MIP_LEVELS, 0, VK_REMAINING_ARRAY_LAYERS};
    VkPipelineStageFlags srcStage = from.stage;

    if (imageAcquired_ && t.state == ResourceState::Undefined
        && imageIndex_ < swapTextures_.size() && textures_.get(swapTextures_[imageIndex_]) == &t) {
        // Discarding the old pixels does not end the presentation engine's
        // read. Chain the first layout transition to the acquire semaphore's
        // COLOR_ATTACHMENT_OUTPUT wait in end_frame; TOP_OF_PIPE would allow
        // that transition to race the preceding presentation under load.
        // Other images keep their own source stages, so offscreen work can
        // still overlap acquisition of the window image.
        srcStage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    }

    if (t.external && !t.acquiredThisFrame) {
        // Frame do decoder: a imagem pertence a uma "fila estrangeira" (o
        // MediaCodec). Aquisição de posse com layout UNDEFINED, que para AHB
        // preserva o conteúdo — é o que o Skia e o Chromium fazem.
        b.srcQueueFamilyIndex = foreign_family(hasForeignQueue_);
        b.dstQueueFamilyIndex = graphicsFamily_;
        b.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        b.srcAccessMask = 0;
        srcStage = VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT;
        t.acquiredThisFrame = true;
        if (current_) {
            u64 id = 0;
            for (auto& [buf, tid] : importedByBuffer_) {
                if (buf == t.nativeBuffer) { id = tid; break; }
            }
            if (id) current_->externalAcquired.push_back(id);
        }
    }

    deviceFunctions_.vkCmdPipelineBarrier(cmd, srcStage, to.stage, 0, 0, nullptr, 0, nullptr, 1, &b);
    t.layout = to.layout;
    t.state = newState;
}

// =============================================================================
// Descritores: pools por frame, resetados quando o fence do frame volta.
// =============================================================================
VkDescriptorSet Backend::allocate_set(FrameContext& frame, VkDescriptorSetLayout layout) noexcept {
    for (u32 attempt = 0; attempt < 2; ++attempt) {
        if (frame.descriptorPoolCursor < frame.descriptorPools.size()) {
            VkDescriptorSetAllocateInfo ai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
            ai.descriptorPool = frame.descriptorPools[frame.descriptorPoolCursor];
            ai.descriptorSetCount = 1;
            ai.pSetLayouts = &layout;
            VkDescriptorSet set = VK_NULL_HANDLE;
            const VkResult r = deviceFunctions_.vkAllocateDescriptorSets(device_, &ai, &set);
            if (r == VK_SUCCESS) return set;
            ++frame.descriptorPoolCursor;   // cheio: próximo pool
            continue;
        }
        // Nenhum pool com espaço: cria mais um para este frame. Em regime o
        // número de pools estabiliza e nada mais é criado.
        VkDescriptorPoolSize sizes[4] = {
            {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 512 * binding::kTextureSlots},
            {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, 512},
            {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 512 * binding::kStorageImageSlots},
            {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 512 * binding::kStorageBufferSlots},
        };
        VkDescriptorPoolCreateInfo pi{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
        pi.maxSets = 512;
        pi.poolSizeCount = 4;
        pi.pPoolSizes = sizes;
        VkDescriptorPool pool = VK_NULL_HANDLE;
        if (deviceFunctions_.vkCreateDescriptorPool(device_, &pi, nullptr, &pool) != VK_SUCCESS) return VK_NULL_HANDLE;
        frame.descriptorPools.push_back(pool);
        frame.descriptorPoolCursor = static_cast<u32>(frame.descriptorPools.size() - 1);
        attempt = 0;
    }
    return VK_NULL_HANDLE;
}

// =============================================================================
// CommandListImpl
// =============================================================================
void CommandListImpl::bind_frame(Backend* backend, FrameContext* frame, VkCommandBuffer cmd) noexcept {
    backend_ = backend;
    frame_ = frame;
    cmd_ = cmd;
    inRenderPass_ = false;
    pipeline_ = nullptr;
    for (TexBinding& t : textures_) t = TexBinding{};
    for (u64& s : storageImages_) s = 0;
    storageBuffer_ = 0;
    storageBuffer1_ = 0;
    uniformBuffer_ = VK_NULL_HANDLE;
    uniformOffset_ = uniformSize_ = 0;
    lastSet_ = VK_NULL_HANDLE;
    dirty_ = true;
    vertices_.clear();
    indexBuffer_ = VK_NULL_HANDLE;
    indexOffset_ = 0;
    hasViewport_ = hasScissor_ = false;
    pushLayout_ = VK_NULL_HANDLE;
    pushBytes_ = labelDepth_ = 0;
}

void CommandListImpl::barrier(TextureHandle texture, ResourceState newState, bool discard) noexcept {
    if (!cmd_) return;
    Texture* t = backend_->texture(texture.id);
    if (!t) return;
    if (inRenderPass_) {
        AUREA_LOG_ERROR("barreira dentro de render pass: ignorada (erro de uso do grafo)");
        return;
    }
    backend_->transition(cmd_, *t, newState, discard);
}

void CommandListImpl::begin_render_pass(const RenderPassBegin& pass) noexcept {
    if (!cmd_) return;
    if (inRenderPass_) return;
    if (pass.color1.valid() || pass.resolve.valid()
        || (pass.color.valid() && backend_->texture(pass.color.id)
            && backend_->texture(pass.color.id)->desc.sampleCount > 1)) {
        // MRT / MSAA / resolve also serve post-processing without depth.
        Texture* c0 = pass.color.valid() ? backend_->texture(pass.color.id) : nullptr;
        Texture* c1 = pass.color1.valid() ? backend_->texture(pass.color1.id) : nullptr;
        Texture* d = pass.depth.valid() ? backend_->texture(pass.depth.id) : nullptr;
        Texture* r0 = pass.resolve.valid() ? backend_->texture(pass.resolve.id) : nullptr;
        Texture* r1 = pass.resolve1.valid() ? backend_->texture(pass.resolve1.id) : nullptr;
        const bool wantDepthResolve = d && pass.depthResolve.valid() && backend_->depth_resolve_supported() && r0;
        Texture* dr = wantDepthResolve ? backend_->texture(pass.depthResolve.id) : nullptr;
        if (!c0 || (pass.depth.valid() && !d) || (pass.color1.valid() && !c1) || (pass.resolve.valid() && !r0)
            || (pass.resolve1.valid() && !r1)) return;
        const bool discardColor = pass.load != LoadOp::Load;
        for (Texture* t : {c0, c1}) {
            if (t && t->state != ResourceState::ColorAttachment) backend_->transition(cmd_, *t, ResourceState::ColorAttachment, discardColor);
        }
        if (d && d->state != ResourceState::DepthAttachment) {
            backend_->transition(cmd_, *d, ResourceState::DepthAttachment, pass.depthLoad != LoadOp::Load);
        }
        for (Texture* t : {r0, r1}) {
            if (t && t->state != ResourceState::ColorAttachment) backend_->transition(cmd_, *t, ResourceState::ColorAttachment, true);
        }
        if (dr && dr->state != ResourceState::DepthAttachment) backend_->transition(cmd_, *dr, ResourceState::DepthAttachment, true);

        Backend::RenderPassKey key;
        key.color0 = c0->format;
        key.color1 = c1 ? c1->format : VK_FORMAT_UNDEFINED;
        key.depth = d ? d->format : VK_FORMAT_UNDEFINED;
        key.samples = std::max(1u, c0->desc.sampleCount);
        key.load = pass.load;
        key.depthLoad = pass.depthLoad;
        key.storeDepth = pass.storeDepth;
        key.resolve = r0 != nullptr;
        key.depthResolve = dr != nullptr;
        u64 ids[6] = {pass.color.id, c1 ? pass.color1.id : 0, d ? pass.depth.id : 0, r0 ? pass.resolve.id : 0,
                      r1 ? pass.resolve1.id : 0, dr ? pass.depthResolve.id : 0};
        VkImageView views[6] = {c0->view, c1 ? c1->view : VK_NULL_HANDLE, d ? d->view : VK_NULL_HANDLE, r0 ? r0->view : VK_NULL_HANDLE,
                                r1 ? r1->view : VK_NULL_HANDLE, dr ? dr->view : VK_NULL_HANDLE};
        VkRenderPassBeginInfo info{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
        info.renderPass = backend_->render_pass(key);
        const Texture& extent = d ? *d : *c0;
        info.framebuffer = backend_->framebuffer(key, ids, views, extent.desc.width, extent.desc.height);
        info.renderArea = {{0, 0}, {extent.desc.width, extent.desc.height}};
        // Um valor de limpeza por anexo (os de resolve/DONT_CARE são ignorados).
        VkClearValue clears[6]{};
        u32 n = 0;
        std::memcpy(clears[n++].color.float32, pass.clear, sizeof(f32) * 4);
        if (c1) std::memcpy(clears[n++].color.float32, pass.clear, sizeof(f32) * 4);
        if (d) clears[n++].depthStencil = {pass.clearDepth, 0};
        info.clearValueCount = n;
        info.pClearValues = clears;
        if (!info.renderPass || !info.framebuffer) {
            // Sem o passe, o quadro sairia sem esta parte e como sucesso.
            (void)backend_->fail_recording(VK_ERROR_OUT_OF_DEVICE_MEMORY, "render pass framebuffer");
            return;
        }
        backend_->device_dispatch().vkCmdBeginRenderPass(cmd_, &info, VK_SUBPASS_CONTENTS_INLINE);
        inRenderPass_ = true;
        dirty_ = true;   // entre passes as texturas trocam de layout
        targetWidth_ = extent.desc.width;
        targetHeight_ = extent.desc.height;
        if (frame_) {
            for (Texture* t : {c0, c1, d, r0, r1, dr}) if (t) t->lastUsedFrame = frame_->frameNumber;
        }
        // O estado depois do passe: o resolve deixa os alvos de 1 amostra em
        // anexo (layout de anexo), como os próprios multiamostrados.
        set_viewport(0, 0, static_cast<f32>(targetWidth_), static_cast<f32>(targetHeight_));
        set_scissor(0, 0, targetWidth_, targetHeight_);
        return;
    }
    if (pass.depth.valid()) {
        // 3D: cor (opcional) + profundidade.
        Texture* d = backend_->texture(pass.depth.id);
        Texture* c = pass.color.valid() ? backend_->texture(pass.color.id) : nullptr;
        if (!d || (pass.color.valid() && !c)) return;
        if (c && c->state != ResourceState::ColorAttachment) {
            backend_->transition(cmd_, *c, ResourceState::ColorAttachment, pass.load != LoadOp::Load);
        }
        if (d->state != ResourceState::DepthAttachment) {
            backend_->transition(cmd_, *d, ResourceState::DepthAttachment, pass.depthLoad != LoadOp::Load);
        }
        VkRenderPassBeginInfo info{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
        info.renderPass = backend_->render_pass(c ? c->format : VK_FORMAT_UNDEFINED, pass.load, d->format,
                                                pass.depthLoad, pass.storeDepth);
        info.framebuffer = backend_->framebuffer(c, *d, pass.depth.id, pass.load, pass.depthLoad, pass.storeDepth);
        info.renderArea = {{0, 0}, {d->desc.width, d->desc.height}};
        VkClearValue clears[2]{};
        u32 n = 0;
        if (c) {
            std::memcpy(clears[n].color.float32, pass.clear, sizeof(f32) * 4);
            ++n;
        }
        clears[n].depthStencil = {pass.clearDepth, 0};
        ++n;
        info.clearValueCount = n;
        info.pClearValues = clears;
        if (!info.renderPass || !info.framebuffer) {
            // Sem o passe, o quadro sairia sem esta parte e como sucesso.
            (void)backend_->fail_recording(VK_ERROR_OUT_OF_DEVICE_MEMORY, "render pass framebuffer");
            return;
        }
        backend_->device_dispatch().vkCmdBeginRenderPass(cmd_, &info, VK_SUBPASS_CONTENTS_INLINE);
        inRenderPass_ = true;
        dirty_ = true;   // entre passes as texturas trocam de layout
        targetWidth_ = d->desc.width;
        targetHeight_ = d->desc.height;
        if (frame_) {
            d->lastUsedFrame = frame_->frameNumber;
            if (c) c->lastUsedFrame = frame_->frameNumber;
        }
        set_viewport(0, 0, static_cast<f32>(targetWidth_), static_cast<f32>(targetHeight_));
        set_scissor(0, 0, targetWidth_, targetHeight_);
        return;
    }
    Texture* t = backend_->texture(pass.color.id);
    if (!t) return;
    // O grafo já deixou o alvo em ColorAttachment; se alguém chamar direto, a
    // transição fica garantida aqui.
    if (t->state != ResourceState::ColorAttachment) {
        backend_->transition(cmd_, *t, ResourceState::ColorAttachment, pass.load != LoadOp::Load);
    }
    VkRenderPassBeginInfo info{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
    info.renderPass = backend_->render_pass(t->format, pass.load);
    info.framebuffer = backend_->framebuffer(*t, pass.load);
    info.renderArea = {{0, 0}, {t->desc.width, t->desc.height}};
    VkClearValue clear{};
    std::memcpy(clear.color.float32, pass.clear, sizeof(f32) * 4);
    info.clearValueCount = pass.load == LoadOp::Clear ? 1 : 0;
    info.pClearValues = &clear;
    if (!info.renderPass || !info.framebuffer) {
        // Sem o passe, o quadro sairia sem esta parte e como sucesso.
        (void)backend_->fail_recording(VK_ERROR_OUT_OF_DEVICE_MEMORY, "render pass framebuffer");
        return;
    }
    backend_->device_dispatch().vkCmdBeginRenderPass(cmd_, &info, VK_SUBPASS_CONTENTS_INLINE);
    inRenderPass_ = true;
    dirty_ = true;   // entre passes as texturas trocam de layout
    targetWidth_ = t->desc.width;
    targetHeight_ = t->desc.height;
    t->lastUsedFrame = frame_ ? frame_->frameNumber : 0;
    set_viewport(0, 0, static_cast<f32>(targetWidth_), static_cast<f32>(targetHeight_));
    set_scissor(0, 0, targetWidth_, targetHeight_);
}

void CommandListImpl::end_render_pass() noexcept {
    if (!inRenderPass_) return;
    backend_->device_dispatch().vkCmdEndRenderPass(cmd_);
    inRenderPass_ = false;
}

void CommandListImpl::bind_pipeline(PipelineHandle pipeline) noexcept {
    if (!cmd_) return;
    const PipelineObject* p = backend_->pipeline(pipeline.id);
    if (!p || !p->pipeline || !p->layout) {
        // 1.0.6: handle inválido (pipeline que não compilou, destruído) não
        // deixa o anterior "amarrado" para o desenho/dispatch seguinte: com
        // pipeline_ nulo eles saem sem chamar o driver.
        pipeline_ = nullptr;
        dirty_ = true;
        return;
    }
    if (p != pipeline_) {
        backend_->device_dispatch().vkCmdBindPipeline(cmd_, p->bindPoint, p->pipeline);
        // Layout diferente invalida o set amarrado.
        if (!pipeline_ || pipeline_->layout != p->layout) dirty_ = true;
        pipeline_ = p;
    }
}

void CommandListImpl::bind_texture(u32 slot, TextureHandle texture, SamplerHandle sampler) noexcept {
    if (slot >= binding::kTextureSlots) return;
    // Dentro de um passe nada muda de layout: o mesmo par já está no conjunto.
    // (Uma cena repete a mesma textura por desenho; cada escrita gastava um
    // conjunto novo de descritores.)
    if (inRenderPass_ && textures_[slot].texture == texture.id && textures_[slot].sampler == sampler.id) return;
    textures_[slot] = TexBinding{texture.id, sampler.id};
    dirty_ = true;
}

void CommandListImpl::bind_storage_image(u32 slot, TextureHandle texture) noexcept {
    if (slot >= binding::kStorageImageSlots) return;
    if (inRenderPass_ && storageImages_[slot] == texture.id) return;
    storageImages_[slot] = texture.id;
    dirty_ = true;
}

void CommandListImpl::bind_storage_buffer(BufferHandle buffer) noexcept {
    bind_storage_buffer_at(0, buffer);
}

void CommandListImpl::bind_storage_buffer_at(u32 slot, BufferHandle buffer) noexcept {
    if (slot > 1) return;
    u64& bound = slot == 0 ? storageBuffer_ : storageBuffer1_;
    if (inRenderPass_ && bound == buffer.id) return;
    bound = buffer.id;
    dirty_ = true;
}

void CommandListImpl::set_uniforms(const void* data, u32 bytes) noexcept {
    if (!frame_ || !data || bytes == 0) return;
    VkBuffer buf = VK_NULL_HANDLE;
    VkDeviceSize off = 0;
    void* ptr = nullptr;
    if (!frame_->uniforms.allocate(bytes, backend_->uniform_alignment(), buf, off, ptr)) {
        (void)backend_->fail_recording(VK_ERROR_OUT_OF_DEVICE_MEMORY, "frame uniform allocation");
        return;
    }
    std::memcpy(ptr, data, bytes);
    if (buf != uniformBuffer_ || bytes != uniformSize_) dirty_ = true;
    uniformBuffer_ = buf;
    uniformOffset_ = static_cast<u32>(off);
    uniformSize_ = bytes;
}

void CommandListImpl::push_constants(const void* data, u32 bytes) noexcept {
    if (!cmd_) return;
    if (!pipeline_ || !data || !bytes) return;
    const u32 count = std::min(bytes, binding::kPushConstantBytes);
    std::memcpy(pushData_, data, count);
    pushBytes_ = std::max(pushBytes_, count);
    pushLayout_ = pipeline_->layout;
    backend_->device_dispatch().vkCmdPushConstants(cmd_, pipeline_->layout,
                       VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT | VK_SHADER_STAGE_COMPUTE_BIT,
                       0, std::min(bytes, binding::kPushConstantBytes), data);
}

void CommandListImpl::set_viewport(f32 x, f32 y, f32 w, f32 h) noexcept {
    if (!cmd_) return;
    VkViewport v{x, y, w, h, 0.0f, 1.0f};
    viewport_ = v; hasViewport_ = true;
    backend_->device_dispatch().vkCmdSetViewport(cmd_, 0, 1, &v);
}

void CommandListImpl::set_scissor(i32 x, i32 y, u32 w, u32 h) noexcept {
    if (!cmd_) return;
    VkRect2D r{{x, y}, {w, h}};
    scissor_ = r; hasScissor_ = true;
    backend_->device_dispatch().vkCmdSetScissor(cmd_, 0, 1, &r);
}

bool CommandListImpl::flush_descriptors() noexcept {
    if (!pipeline_) return false;
    if (!dirty_) {
        // Só o deslocamento do uniform mudou: reamarra o mesmo set com o novo
        // deslocamento dinâmico (barato: nada é escrito no set).
        return true;
    }
    VkDescriptorImageInfo images[binding::kTextureSlots]{};
    VkDescriptorImageInfo storage[binding::kStorageImageSlots]{};
    VkDescriptorBufferInfo ubo{};
    VkDescriptorBufferInfo ssbo{};
    VkDescriptorBufferInfo ssbo1{};
    VkWriteDescriptorSet writes[binding::kBindingCount]{};
    u32 n = 0;
    DescriptorKey key;
    u64* k = key.word;
    u64 generalMask = 0;

    Texture& dummy = backend_->dummy_texture();
    for (u32 i = 0; i < binding::kTextureSlots; ++i) {
        Texture* t = textures_[i].texture ? backend_->texture(textures_[i].texture) : nullptr;
        if (t && !t->view) t = nullptr;   // 1.0.6: view que não existe nunca vai ao driver
        const SamplerObject* s = textures_[i].sampler ? backend_->sampler(textures_[i].sampler) : nullptr;
        images[i].imageView = t ? t->view : dummy.view;
        images[i].imageLayout = t && t->layout == VK_IMAGE_LAYOUT_GENERAL ? VK_IMAGE_LAYOUT_GENERAL
                                                                         : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        images[i].sampler = s ? s->sampler : backend_->default_sampler();
        if (t) t->lastUsedFrame = frame_->frameNumber;
        *k++ = handle_word(images[i].imageView);
        *k++ = handle_word(images[i].sampler);
        if (images[i].imageLayout == VK_IMAGE_LAYOUT_GENERAL) generalMask |= 1ull << i;
        writes[n] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        writes[n].dstBinding = i;
        writes[n].descriptorCount = 1;
        writes[n].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        writes[n].pImageInfo = &images[i];
        ++n;
    }

    ubo.buffer = uniformBuffer_ ? uniformBuffer_ : backend_->dummy_buffer().buffer;
    ubo.offset = 0;
    ubo.range = uniformBuffer_ ? std::max<u32>(uniformSize_, 16) : 16;
    writes[n] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    writes[n].dstBinding = binding::kUniform;
    writes[n].descriptorCount = 1;
    writes[n].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
    writes[n].pBufferInfo = &ubo;
    ++n;

    Texture& dummyStorage = backend_->dummy_storage();
    for (u32 i = 0; i < binding::kStorageImageSlots; ++i) {
        Texture* t = storageImages_[i] ? backend_->texture(storageImages_[i]) : nullptr;
        // 1.0.6: storage só de imagem criada com STORAGE e com view: o
        // descritor de uma imagem sem o uso é lido pelo driver no dispatch.
        if (t && (!t->view || !t->desc.storage)) {
            static std::atomic<bool> logged{false};
            if (!logged.exchange(true))
                AUREA_LOG_ERROR("storage image sem uso STORAGE/view no slot %u: reserva no lugar", i);
            t = nullptr;
        }
        storage[i].imageView = t ? t->view : dummyStorage.view;
        storage[i].imageLayout = VK_IMAGE_LAYOUT_GENERAL;
        *k++ = handle_word(storage[i].imageView);
        writes[n] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        writes[n].dstBinding = binding::kStorageImage0 + i;
        writes[n].descriptorCount = 1;
        writes[n].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
        writes[n].pImageInfo = &storage[i];
        ++n;
    }

    Buffer* sb = storageBuffer_ ? backend_->buffer(storageBuffer_) : nullptr;
    ssbo.buffer = sb ? sb->buffer : backend_->dummy_buffer().buffer;
    ssbo.offset = 0;
    ssbo.range = VK_WHOLE_SIZE;
    writes[n] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    writes[n].dstBinding = binding::kStorageBuffer;
    writes[n].descriptorCount = 1;
    writes[n].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    writes[n].pBufferInfo = &ssbo;
    ++n;

    Buffer* sb1 = storageBuffer1_ ? backend_->buffer(storageBuffer1_) : nullptr;
    ssbo1.buffer = sb1 ? sb1->buffer : backend_->dummy_buffer().buffer;
    ssbo1.offset = 0;
    ssbo1.range = VK_WHOLE_SIZE;
    writes[n] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    writes[n].dstBinding = binding::kStorageBuffer1;
    writes[n].descriptorCount = 1;
    writes[n].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    writes[n].pBufferInfo = &ssbo1;
    ++n;

    *k++ = handle_word(pipeline_->setLayout);
    *k++ = generalMask;
    *k++ = handle_word(ubo.buffer);
    *k++ = ubo.range;
    *k++ = handle_word(ssbo.buffer);
    *k++ = handle_word(ssbo1.buffer);
    VkDescriptorSet set = VK_NULL_HANDLE;
    if (const auto known = frame_->descriptorSets.find(key); known != frame_->descriptorSets.end()) {
        set = known->second;
    } else {
        set = backend_->allocate_set(*frame_, pipeline_->setLayout);
        if (!set) {
            (void)backend_->fail_recording(VK_ERROR_OUT_OF_DEVICE_MEMORY, "frame descriptor allocation");
            return false;
        }
        for (u32 i = 0; i < n; ++i) writes[i].dstSet = set;
        backend_->device_dispatch().vkUpdateDescriptorSets(backend_->device(), n, writes, 0, nullptr);
        frame_->descriptorSets.emplace(key, set);
    }
    const u32 dynamicOffset = uniformBuffer_ ? uniformOffset_ : 0;
    backend_->device_dispatch().vkCmdBindDescriptorSets(cmd_, pipeline_->bindPoint, pipeline_->layout, 0, 1, &set, 1, &dynamicOffset);
    dirty_ = false;
    lastSet_ = set;
    return true;
}

bool CommandListImpl::prepare_draw() noexcept {
    if (!inRenderPass_ || !pipeline_) return false;
    if (dirty_) return flush_descriptors();
    if (lastSet_) {
        const u32 dynamicOffset = uniformBuffer_ ? uniformOffset_ : 0;
        backend_->device_dispatch().vkCmdBindDescriptorSets(cmd_, pipeline_->bindPoint, pipeline_->layout, 0, 1, &lastSet_, 1, &dynamicOffset);
    }
    return true;
}

void CommandListImpl::draw(u32 vertexCount, u32 instanceCount, u32 firstVertex) noexcept {
    if (!prepare_draw()) return;
    backend_->device_dispatch().vkCmdDraw(cmd_, vertexCount, instanceCount, firstVertex, 0);
}

void CommandListImpl::bind_vertex_buffer(u32 binding, BufferHandle buffer, u64 offset) noexcept {
    if (!cmd_) return;
    Buffer* b = backend_->buffer(buffer.id);
    if (!b) return;
    const VkDeviceSize off = offset;
    if (vertices_.size() <= binding) vertices_.resize(static_cast<usize>(binding) + 1);
    vertices_[binding] = VertexBinding{b->buffer, off};
    backend_->device_dispatch().vkCmdBindVertexBuffers(cmd_, binding, 1, &b->buffer, &off);
}

void CommandListImpl::bind_index_buffer(BufferHandle buffer, u64 offset, IndexType type) noexcept {
    if (!cmd_) return;
    Buffer* b = backend_->buffer(buffer.id);
    if (!b) return;
    indexBuffer_ = b->buffer; indexOffset_ = offset;
    indexType_ = type == IndexType::U16 ? VK_INDEX_TYPE_UINT16 : VK_INDEX_TYPE_UINT32;
    backend_->device_dispatch().vkCmdBindIndexBuffer(cmd_, b->buffer, offset, indexType_);
}

void CommandListImpl::draw_indexed(u32 indexCount, u32 instanceCount, u32 firstIndex, i32 vertexOffset,
                                   u32 firstInstance) noexcept {
    if (!prepare_draw()) return;
    backend_->device_dispatch().vkCmdDrawIndexed(cmd_, indexCount, instanceCount, firstIndex, vertexOffset, firstInstance);
}

void CommandListImpl::dispatch(u32 x, u32 y, u32 z) noexcept {
    if (!cmd_ || inRenderPass_ || !pipeline_ || pipeline_->bindPoint != VK_PIPELINE_BIND_POINT_COMPUTE) return;
    if (!pipeline_->pipeline || !pipeline_->layout) return;
    // Grade vazia: nada a fazer (e há driver que não gosta de 0).
    if (!x || !y || !z) return;
    const auto& count = backend_->caps_.maxComputeWorkGroupCount;
    if (x > count[0] || y > count[1] || z > count[2]) {
        static std::atomic<bool> logged{false};
        if (!logged.exchange(true))
            AUREA_LOG_ERROR("dispatch %ux%ux%u acima do limite do aparelho (%ux%ux%u): passe ignorado", x, y, z,
                            count[0], count[1], count[2]);
        return;
    }
    if (dirty_ && !flush_descriptors()) return;
    if (!lastSet_) return;   // sem descritores amarrados o driver lê um set nulo
    const VkPipeline handle = pipeline_->pipeline;
    const bool proven = std::find(provenDispatch_.begin(), provenDispatch_.end(), handle) != provenDispatch_.end();
    bool guarded = !proven;
#if defined(__ANDROID__)
    // Adreno also crashed hundreds of frames into the same export. A pipeline
    // that succeeded with an earlier frame's resources can still crash later.
    constexpr u32 qualcommVendorId = 0x5143;
    guarded |= frame_->offscreen && backend_->caps_.vendorId == qualcommVendorId;
#endif
    if (guarded) backend_->guard_begin(pipeline_->guardKey, pipeline_->guardName);
    backend_->device_dispatch().vkCmdDispatch(cmd_, x, y, z);
    if (guarded) backend_->guard_end();
    if (!proven) {
        // Handles de pipelines destruídos podem ser reaproveitados pelo driver:
        // a lista é curta (efeitos de compute), então só cresce até um teto.
        if (provenDispatch_.size() >= 64) provenDispatch_.erase(provenDispatch_.begin());
        provenDispatch_.push_back(handle);
    }
}

void CommandListImpl::storage_barrier() noexcept {
    if (!cmd_ || inRenderPass_) return;
    constexpr auto stages = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT |
                            VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT;
    VkMemoryBarrier memory{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    memory.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
    memory.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT |
                           VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
    backend_->device_dispatch().vkCmdPipelineBarrier(cmd_, stages, stages, 0,
                         1, &memory, 0, nullptr, 0, nullptr);
}

Status CommandListImpl::copy_buffer(BufferHandle src, BufferHandle dst, u64 bytes) noexcept {
    if (!cmd_ || inRenderPass_) return Errc::InvalidState;
    const Buffer* from = backend_->buffer(src.id);
    const Buffer* to = backend_->buffer(dst.id);
    if (!from || !to || src.id == dst.id || !bytes || bytes % 4 ||
        bytes > from->desc.bytes || bytes > to->desc.bytes ||
        !has_flag(from->desc.usage, BufferUsage::TransferSrc) ||
        !has_flag(to->desc.usage, BufferUsage::TransferDst)) return Errc::InvalidArgument;

    storage_barrier();
    const VkBufferCopy copy{0, 0, bytes};
    backend_->device_dispatch().vkCmdCopyBuffer(cmd_, from->buffer, to->buffer, 1, &copy);
    if (to->desc.access == MemoryAccess::Readback) {
        VkMemoryBarrier visible{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        visible.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        visible.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
        backend_->device_dispatch().vkCmdPipelineBarrier(cmd_, VK_PIPELINE_STAGE_TRANSFER_BIT,
                             VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &visible, 0, nullptr, 0, nullptr);
    }
    storage_barrier();
    return OkStatus;
}

void CommandListImpl::copy_texture(TextureHandle src, TextureHandle dst) noexcept {
    if (!cmd_) return;
    Texture* s = backend_->texture(src.id);
    Texture* d = backend_->texture(dst.id);
    if (!s || !d || inRenderPass_) return;
    backend_->transition(cmd_, *s, ResourceState::TransferSrc, false);
    backend_->transition(cmd_, *d, ResourceState::TransferDst, true);
    VkImageCopy region{};
    region.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    region.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    region.extent = {std::min(s->desc.width, d->desc.width), std::min(s->desc.height, d->desc.height), 1};
    backend_->device_dispatch().vkCmdCopyImage(cmd_, s->image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, d->image,
                   VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
}

void CommandListImpl::copy_texture_to_buffer(TextureHandle src, BufferHandle dst) noexcept {
    if (!cmd_) return;
    Texture* s = backend_->texture(src.id);
    Buffer* b = backend_->buffer(dst.id);
    if (!s || !b || inRenderPass_) return;
    backend_->transition(cmd_, *s, ResourceState::TransferSrc, false);
    VkBufferImageCopy region{};
    region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    region.imageExtent = {s->desc.width, s->desc.height, 1};
    backend_->device_dispatch().vkCmdCopyImageToBuffer(cmd_, s->image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, b->buffer, 1, &region);
    // A CPU lê o buffer depois do fence (export): a escrita da cópia tem de
    // ficar disponível para o domínio do host.
    VkBufferMemoryBarrier hb{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER};
    hb.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    hb.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
    hb.srcQueueFamilyIndex = hb.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    hb.buffer = b->buffer;
    hb.offset = 0;
    hb.size = VK_WHOLE_SIZE;
    backend_->device_dispatch().vkCmdPipelineBarrier(cmd_, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 0, nullptr, 1, &hb, 0,
                         nullptr);
}

// Medição: um timestamp BOTTOM_OF_PIPE no começo e no fim de cada passe (fora
// de render pass, onde GPUs tile-based medem de forma confiável). BOTTOM nos
// dois lados: o início espera o passe anterior terminar, então os tempos não
// se sobrepõem e a soma bate com o total do frame.
void CommandListImpl::begin_timer(const char* label) noexcept {
    if (!frame_ || !frame_->queries || !backend_->timers_enabled() || inRenderPass_) return;
    const u32 index = static_cast<u32>(frame_->timerLabels.size());
    if (index >= backend_->max_timers()) return;
    frame_->timerLabels.push_back(label);
    frame_->timerStack.push_back(index);
    backend_->device_dispatch().vkCmdWriteTimestamp(cmd_, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, frame_->queries, 2 + index * 2);
    frame_->timersWritten = true;
}

void CommandListImpl::end_timer() noexcept {
    if (!frame_ || !frame_->queries || frame_->timerStack.empty() || inRenderPass_) return;
    const u32 index = frame_->timerStack.back();
    frame_->timerStack.pop_back();
    backend_->device_dispatch().vkCmdWriteTimestamp(cmd_, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, frame_->queries, 2 + index * 2 + 1);
}

void CommandListImpl::begin_label(const char* label) noexcept {
    if (!cmd_) return;
    if (!label) return;
    ++labelDepth_;
    if (!backend_->debug_utils() || !backend_->device_dispatch().vkCmdBeginDebugUtilsLabelEXT) return;
    VkDebugUtilsLabelEXT l{VK_STRUCTURE_TYPE_DEBUG_UTILS_LABEL_EXT};
    l.pLabelName = label;
    backend_->device_dispatch().vkCmdBeginDebugUtilsLabelEXT(cmd_, &l);
}

void CommandListImpl::end_label() noexcept {
    if (!cmd_) return;
    if (!labelDepth_) return;
    --labelDepth_;
    if (!backend_->debug_utils() || !backend_->device_dispatch().vkCmdEndDebugUtilsLabelEXT) return;
    backend_->device_dispatch().vkCmdEndDebugUtilsLabelEXT(cmd_);
}

Status CommandListImpl::finish_pass() noexcept {
    if (!backend_) return Status{Errc::InvalidState, "sem backend"};
    if (!backend_->recordingStatus_.ok()) return backend_->recordingStatus_;
    if (!frame_ || !cmd_) return Status{Errc::InvalidState, "sem frame"};
#if defined(__ANDROID__)
    // Android segments run as fenced offscreen frames in Renderer. Recording
    // another primary inside this frame triggered native Adreno driver crashes.
    return OkStatus;
#else
    ++frame_->passesInCommandBuffer;
    // So o export (offscreen) e fatiado: a previa manda o quadro inteiro num
    // job, como antes - fatiar a cada 8 passes e esperar a GPU entre fatias
    // custava 2 a 7 esperas por quadro com o renderMutex_ preso ("travando").
    if (!backend_->passesPerCommandBuffer_ || !frame_->offscreen
        || frame_->passesInCommandBuffer < backend_->passesPerCommandBuffer_
        || inRenderPass_ || labelDepth_ || !frame_->timerStack.empty()) return OkStatus;

    // Keep every pass/sample, but bound the work admitted in each GPU batch.
    // All primaries still own the same frame's descriptors and staging data.
    FrameContext& f = *frame_;
    if (const VkResult r = backend_->device_dispatch().vkEndCommandBuffer(cmd_); r != VK_SUCCESS)
        return backend_->fail_recording(r, "vkEndCommandBuffer checkpoint");
    if (f.commandBufferCount == f.commandBuffers.size()) {
        VkCommandBufferAllocateInfo ai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        ai.commandPool = f.pool;
        ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        ai.commandBufferCount = 1;
        VkCommandBuffer next = VK_NULL_HANDLE;
        if (const VkResult r = backend_->device_dispatch().vkAllocateCommandBuffers(backend_->device(), &ai, &next); r != VK_SUCCESS)
            return backend_->fail_recording(r, "vkAllocateCommandBuffers checkpoint");
        f.commandBuffers.push_back(next);
    }
    f.cmd = f.commandBuffers[f.commandBufferCount++];
    VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    if (const VkResult r = backend_->device_dispatch().vkBeginCommandBuffer(f.cmd, &bi); r != VK_SUCCESS)
        return backend_->fail_recording(r, "vkBeginCommandBuffer checkpoint");
    cmd_ = f.cmd;
    f.passesInCommandBuffer = 0;
    // The graph aliases transient images. This dependency also covers accesses
    // across primaries when the logical resources happen to retain a layout.
    VkMemoryBarrier memory{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    memory.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT;
    memory.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
    backend_->device_dispatch().vkCmdPipelineBarrier(cmd_, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                         VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 1, &memory, 0, nullptr, 0, nullptr);

    // Layouts use the same complete push-constant range. Preserve the tail
    // after a caller overwrites only a prefix, as the unsplit buffer does.
    if (pushLayout_ && pushBytes_)
        backend_->device_dispatch().vkCmdPushConstants(cmd_, pushLayout_, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT
                           | VK_SHADER_STAGE_COMPUTE_BIT, 0, pushBytes_, pushData_);
    if (pipeline_) {
        backend_->device_dispatch().vkCmdBindPipeline(cmd_, pipeline_->bindPoint, pipeline_->pipeline);
        if (!dirty_ && lastSet_) {
            const u32 offset = uniformBuffer_ ? uniformOffset_ : 0;
            backend_->device_dispatch().vkCmdBindDescriptorSets(cmd_, pipeline_->bindPoint, pipeline_->layout,
                                    0, 1, &lastSet_, 1, &offset);
        }
    }
    for (u32 i = 0; i < vertices_.size(); ++i) if (vertices_[i].buffer)
        backend_->device_dispatch().vkCmdBindVertexBuffers(cmd_, i, 1, &vertices_[i].buffer, &vertices_[i].offset);
    if (indexBuffer_) backend_->device_dispatch().vkCmdBindIndexBuffer(cmd_, indexBuffer_, indexOffset_, indexType_);
    if (hasViewport_) backend_->device_dispatch().vkCmdSetViewport(cmd_, 0, 1, &viewport_);
    if (hasScissor_) backend_->device_dispatch().vkCmdSetScissor(cmd_, 0, 1, &scissor_);
    return OkStatus;
#endif
}

// =============================================================================
// Frame
// =============================================================================
void Backend::run_deferred(FrameContext& f) noexcept {
    // Cópia antes de rodar: uma destruição pode, em cascata, adiar outra.
    std::vector<DeferredRelease> list;
    list.swap(f.deferred);
    for (const DeferredRelease& d : list) if (d.fn) d.fn(d.ctx);
    list.clear();
    if (f.deferred.empty()) f.deferred.swap(list);   // devolve a capacidade
}

void Backend::collect_timings(FrameContext& f) noexcept {
    if (!f.timersWritten || !f.queries) return;
    const u32 count = static_cast<u32>(f.timerLabels.size());
    const u32 queries = 2 + count * 2;
    u64 values[2 + kMaxTimers * 2]{};
    const VkResult r = deviceFunctions_.vkGetQueryPoolResults(device_, f.queries, 0, queries, sizeof(values), values,
                                             sizeof(u64), VK_QUERY_RESULT_64_BIT);
    f.timersWritten = false;
    if (r != VK_SUCCESS) return;
    const f64 toMs = static_cast<f64>(timestampPeriod_) * 1e-6;
    timings_.clear();
    for (u32 i = 0; i < count; ++i) {
        const u64 a = values[2 + i * 2] & timestampMask_;
        const u64 b = values[2 + i * 2 + 1] & timestampMask_;
        GpuTiming t;
        t.label = f.timerLabels[i];
        t.id = i;
        t.ms = b >= a ? static_cast<f32>(static_cast<f64>(b - a) * toMs) : 0.0f;
        timings_.push_back(t);
    }
    const u64 start = values[0] & timestampMask_;
    const u64 end = values[1] & timestampMask_;
    timingTotalMs_ = end >= start ? static_cast<f32>(static_cast<f64>(end - start) * toMs) : 0.0f;
    timingsValid_ = true;
}

u32 Backend::read_gpu_timings(GpuTiming* out, u32 capacity, f32* totalMs) noexcept {
    if (!timingsValid_) return 0;
    const u32 n = std::min<u32>(capacity, static_cast<u32>(timings_.size()));
    for (u32 i = 0; i < n; ++i) out[i] = timings_[i];
    if (totalMs) *totalMs = timingTotalMs_;
    return n;
}

Status Backend::fail_recording(VkResult result, const char* operation) noexcept {
    if (recordingStatus_.ok()) {
        recordingStatus_ = check(result, operation);
        (void)note_device_lost(result);
        AUREA_LOG_ERROR("vulkan: recording stopped until reinitialize: %s (%s)", operation, result_name(result));
    }
    // A prefix of a chunked frame may already be submitted. Its tracked layouts
    // cannot be reused. Keep deferred releases until wait_idle/shutdown drains
    // every submitted prefix; never fake device loss for a recording failure.
    if (current_) current_->timersWritten = false;
    current_ = nullptr;
    commands_.bind_frame(this, nullptr, VK_NULL_HANDLE);
    return recordingStatus_;
}

Status Backend::prepare_reinitialization(u64 timeoutNs) noexcept {
    if (deviceLost_) return OkStatus;
    if (!device_) return Status{Errc::InvalidState};
    if (recordingStatus_.ok()) return OkStatus;
    if (!recoveryFence_) {
        VkFenceCreateInfo info{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        VkResult result = deviceFunctions_.vkCreateFence(device_, &info, nullptr, &recoveryFence_);
        if (note_device_lost(result)) return OkStatus;
        if (result != VK_SUCCESS) return check(result, "vkCreateFence recovery");
        // Fence signal scope covers every earlier submission, including
        // uploads and a partially submitted frame. No invalid layouts reused.
        result = deviceFunctions_.vkQueueSubmit(queue_, 0, nullptr, recoveryFence_);
        if (note_device_lost(result)) return OkStatus;
        if (result != VK_SUCCESS) {
            deviceFunctions_.vkDestroyFence(device_, recoveryFence_, nullptr);
            recoveryFence_ = VK_NULL_HANDLE;
            return check(result, "vkQueueSubmit recovery");
        }
    }
    const VkResult result = deviceFunctions_.vkWaitForFences(device_, 1, &recoveryFence_, VK_TRUE, timeoutNs);
    if (note_device_lost(result)) return OkStatus;
    if (result == VK_TIMEOUT) return Status{Errc::Timeout, "GPU atrasada"};
    return check(result, "vkWaitForFences recovery");
}

Status Backend::begin_frame(FrameBegin& out) noexcept {
    if (leasedSwapchain_) return Status{Errc::Busy, "presentable frame lease active"};
    return begin_frame_impl(out, true);
}

Status Backend::begin_presentable_frame_lease() noexcept {
    if (leasedSwapchain_) return Status{Errc::Busy, "presentable frame lease active"};
    if (!current_ || !imageAcquired_ || !swapchain_ || swapchainDirty_
        || imageIndex_ >= swapTextures_.size()) return Errc::SurfaceLost;
    leasedSwapchain_ = swapchain_;
    leasedImageIndex_ = imageIndex_;
    leasedDisplay_.backbuffer = TextureHandle{swapTextures_[imageIndex_]};
    leasedDisplay_.backbufferWidth = swapExtent_.width;
    leasedDisplay_.backbufferHeight = swapExtent_.height;
    leasedDisplay_.backbufferFormat = from_vk(swapFormat_);
    switch (swapTransform_) {
        case VK_SURFACE_TRANSFORM_ROTATE_90_BIT_KHR: leasedDisplay_.rotation = SurfaceRotation::Rotate90; break;
        case VK_SURFACE_TRANSFORM_ROTATE_180_BIT_KHR: leasedDisplay_.rotation = SurfaceRotation::Rotate180; break;
        case VK_SURFACE_TRANSFORM_ROTATE_270_BIT_KHR: leasedDisplay_.rotation = SurfaceRotation::Rotate270; break;
        default: leasedDisplay_.rotation = SurfaceRotation::None; break;
    }
    return OkStatus;
}

Status Backend::begin_leased_frame(FrameBegin& out) noexcept {
    if (deviceLost_) return Errc::DeviceLost;
    if (!leasedSwapchain_ || leasedSwapchain_ != swapchain_ || swapchainDirty_ || !heldImage_
        || imageIndex_ != leasedImageIndex_ || imageIndex_ >= swapTextures_.size()
        || leasedDisplay_.backbuffer.id != swapTextures_[imageIndex_]
        || leasedDisplay_.backbufferWidth != swapExtent_.width
        || leasedDisplay_.backbufferHeight != swapExtent_.height)
        return Status{Errc::SurfaceLost, "leased display target changed"};
    VkSurfaceCapabilitiesKHR surfaceCaps{};
    const VkResult queried = surface_ ? instanceFunctions_.vkGetPhysicalDeviceSurfaceCapabilitiesKHR(physical_, surface_, &surfaceCaps)
        : VK_ERROR_SURFACE_LOST_KHR;
    if (note_device_lost(queried)) return Errc::DeviceLost;
    if (queried != VK_SUCCESS || surfaceCaps.currentTransform != swapCapsTransform_) {
        swapchainDirty_ = true;
        return Status{Errc::SurfaceLost, "leased display transform changed"};
    }
    const Status begun = begin_frame_impl(out, false);
    if (!begun.ok()) return begun;
    current_->offscreen = false;
    imageAcquired_ = true;
    imageAcquireWait_ = false; // initial discarded submission consumed acquire
    out.backbuffer = leasedDisplay_.backbuffer;
    out.backbufferWidth = leasedDisplay_.backbufferWidth;
    out.backbufferHeight = leasedDisplay_.backbufferHeight;
    out.backbufferFormat = leasedDisplay_.backbufferFormat;
    out.rotation = leasedDisplay_.rotation;
    return OkStatus;
}

void Backend::end_presentable_frame_lease() noexcept {
    leasedSwapchain_ = VK_NULL_HANDLE;
    leasedDisplay_ = {};
    leasedImageIndex_ = 0;
    // A cancelled acquired image remains held for the next surface render.
    // Resize/detach already wait for actual work before destroying swapchain.
}

Status Backend::begin_offscreen_frame(FrameBegin& out) noexcept {
    return begin_frame_impl(out, false);
}

Status Backend::begin_frame_impl(FrameBegin& out, bool withSurface) noexcept {
    out = FrameBegin{};
    if (!initialized_) return Status{Errc::InvalidState, "backend nao inicializado"};
    if (deviceLost_) return Status{Errc::DeviceLost, "dispositivo perdido"};
    if (!recordingStatus_.ok()) return recordingStatus_;
    if (current_) return Status{Errc::InvalidState, "frame ja aberto"};
    collect_immediate();
    // A finished slot may not be reused for two more frames. Retire its old
    // allocations now, before the next frame allocates replacement targets.
    for (u32 i = 0; i < framesInFlight_; ++i) {
        FrameContext& done = frames_[i];
        if (done.submitted && !done.deferred.empty()
                && deviceFunctions_.vkWaitForFences(device_, 1, &done.fence, VK_TRUE, 0) == VK_SUCCESS)
            run_deferred(done);
    }
    // Completed upload/readback retirements can leave large empty blocks.
    // Return only genuinely unused backing before next-frame admission - mas
    // nao a cada quadro: vkFreeMemory/vkAllocateMemory alternando a cada
    // frame (bloco zerado pelo kernel) custava milissegundos na previa.
    if (++trimCountdown_ >= 90) { trimCountdown_ = 0; allocator_.trim_empty_blocks(); }

    // Retire completed resources before retrying a present that ran out of
    // memory, while keeping surface errors outside the command recording.
    if (withSurface
#if defined(AUREA_VK_HOST_PRESENT)
        && !host_.active
#endif
    ) {
        if (const Status surface = prepare_surface_frame(); !surface.ok()) return surface;
    }

    FrameContext& f = frames_[frameCursor_];
    if (f.submitted) {
        const VkResult w = deviceFunctions_.vkWaitForFences(device_, 1, &f.fence, VK_TRUE, 2'000'000'000ull);
        if (note_device_lost(w)) return Status{Errc::DeviceLost, "fence"};
        if (w == VK_TIMEOUT) return Status{Errc::Timeout, "GPU atrasada: frame pulado"};
        if (w != VK_SUCCESS) return fail_recording(w, "vkWaitForFences frame");
        collect_timings(f);
        run_deferred(f);
        // Imagens importadas que ninguém usa há kImportIdleFrames quadros: a
        // importação é soltada (o decoder pode ter trocado de buffers após um
        // seek, um codec recriado ou o fechamento do clipe).
        // 0.4.5 (prévia que degradava tocando): eram 600 quadros, conferidos só
        // no quadro exato múltiplo de 120 — e pulados se um grafo segmentado
        // estivesse aberto nele. Tocando a 30 fps isso segurava ~20–40 s de
        // buffers de cada decoder já fechado (cada clipe tem o próprio pool:
        // ~90 MB em 1080p, ~200 MB em 4K), fora da verba do MemoryManager. Num
        // projeto com cortes a memória subia até a GPU recusar alocações e a
        // prévia congelar/ficar preta. O conjunto em uso (o ImageReader e o
        // pool RGBA giram em ~12 buffers) volta a cada poucos quadros, então
        // não é reimportado; a fila adiada protege as leituras em voo.
        if (!externalImageScopes_ && frameNumber_ >= nextImportSweepFrame_) {
            nextImportSweepFrame_ = frameNumber_ + kImportSweepFrames;
            std::vector<u64> stale;
            for (auto& [buf, id] : importedByBuffer_) {
                const Texture* t = textures_.get(id);
                if (!t || frameNumber_ > t->lastUsedFrame + kImportIdleFrames) stale.push_back(id);
            }
            for (u64 id : stale) destroy_texture(TextureHandle{id});
        }
    }
    f.submitted = false;
    f.offscreen = !withSurface;
    f.frameNumber = ++frameNumber_;
    for (VkDescriptorPool p : f.descriptorPools)
        if (const VkResult r = deviceFunctions_.vkResetDescriptorPool(device_, p, 0); r != VK_SUCCESS)
            return fail_recording(r, "vkResetDescriptorPool frame");
    f.descriptorPoolCursor = 0;
    f.descriptorSets.clear();
    f.uniforms.reset();
    f.staging.reset();
    f.timerLabels.clear();
    f.timerStack.clear();
    f.externalAcquired.clear();
    uploadBytesFrame_ = 0;

    f.cmd = f.commandBuffers.front();
    f.commandBufferCount = 1;
    f.passesInCommandBuffer = 0;
    if (const VkResult r = deviceFunctions_.vkResetCommandPool(device_, f.pool, 0); r != VK_SUCCESS)
        return fail_recording(r, "vkResetCommandPool");
    VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    if (const VkResult r = deviceFunctions_.vkBeginCommandBuffer(f.cmd, &bi); r != VK_SUCCESS)
        return fail_recording(r, "vkBeginCommandBuffer frame");
    if (f.queries && timersEnabled_) {
        deviceFunctions_.vkCmdResetQueryPool(f.cmd, f.queries, 0, f.queryCount);
        deviceFunctions_.vkCmdWriteTimestamp(f.cmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, f.queries, 0);
    }
    current_ = &f;
    commands_.bind_frame(this, &f, f.cmd);

    out.commands = &commands_;
    out.frameNumber = frameNumber_;

    imageAcquired_ = false;
    imageAcquireWait_ = false;
    // Frame offscreen (prévia de efeito, export): nada de swapchain. A imagem
    // da tela não é nossa, e apresentar daqui seria apresentar o quadro errado.
    if (!withSurface) return OkStatus;
#if defined(AUREA_VK_HOST_PRESENT)
    if (host_.active) {
        host_begin_frame(f, out);
        return OkStatus;
    }
#endif
    if (swapchain_ && !swapchainDirty_) {
        // A discarded frame keeps ownership of one acquired image. Reuse
        // it instead of acquiring another and exhausting the swapchain.
        // Its earlier acquire semaphore was consumed by that submission.
        const bool reuseHeld = heldImage_;
        u32 index = reuseHeld ? imageIndex_ : 0;
        const VkResult r = reuseHeld ? VK_SUCCESS
            : deviceFunctions_.vkAcquireNextImageKHR(device_, swapchain_, 1'000'000'000ull, f.acquired,
                                   VK_NULL_HANDLE, &index);
        if (r == VK_SUCCESS || r == VK_SUBOPTIMAL_KHR) {
            if (r == VK_SUBOPTIMAL_KHR) swapchainSuboptimal_ = true;
            imageAcquired_ = true;
            imageAcquireWait_ = !reuseHeld;
            imageIndex_ = index;
            Texture* t = textures_.get(swapTextures_[index]);
            // Conteúdo anterior do swapchain não interessa: o passe de
            // saída limpa. UNDEFINED evita uma leitura inútil da imagem.
            if (!reuseHeld) {
                t->state = ResourceState::Undefined;
                t->layout = VK_IMAGE_LAYOUT_UNDEFINED;
            }
            out.backbuffer = TextureHandle{swapTextures_[index]};
            out.backbufferWidth = swapExtent_.width;
            out.backbufferHeight = swapExtent_.height;
            out.backbufferFormat = from_vk(swapFormat_);
            switch (swapTransform_) {
                case VK_SURFACE_TRANSFORM_ROTATE_90_BIT_KHR:  out.rotation = SurfaceRotation::Rotate90; break;
                case VK_SURFACE_TRANSFORM_ROTATE_180_BIT_KHR: out.rotation = SurfaceRotation::Rotate180; break;
                case VK_SURFACE_TRANSFORM_ROTATE_270_BIT_KHR: out.rotation = SurfaceRotation::Rotate270; break;
                default: out.rotation = SurfaceRotation::None; break;
            }
        } else if (r == VK_ERROR_DEVICE_LOST) {
            return fail_recording(r, "vkAcquireNextImageKHR");
        } else {
            // Sem imagem neste vsync (superfície sumindo, timeout): o frame
            // segue sem backbuffer — gravado e submetido vazio, o que mantém
            // os fences e a fila de destruição andando.
            AUREA_LOG_WARN("swapchain: aquisicao falhou (%s)", result_name(r));
            swapchainDirty_ = r == VK_ERROR_OUT_OF_DATE_KHR || r == VK_ERROR_SURFACE_LOST_KHR;
        }
    }
    return OkStatus;
}

Status Backend::prepare_surface_frame() noexcept {
    // Android can report SUBOPTIMAL on every frame with its preferred transform
    // unchanged. Rebuild on a real transform/size change or OUT_OF_DATE.
    if (swapchainSuboptimal_ && !swapchainDirty_ && surface_ && frameNumber_ >= suboptimalCheckFrame_) {
        swapchainSuboptimal_ = false;
        suboptimalCheckFrame_ = frameNumber_ + 30;
        VkSurfaceCapabilitiesKHR caps{};
        const VkResult result = instanceFunctions_.vkGetPhysicalDeviceSurfaceCapabilitiesKHR(physical_, surface_, &caps);
        if (result != VK_SUCCESS) {
            (void)note_device_lost(result);
            swapchainDirty_ = result == VK_ERROR_SURFACE_LOST_KHR;
            return check(result, "vkGetPhysicalDeviceSurfaceCapabilitiesKHR");
        }
        swapchainDirty_ = caps.currentTransform != swapCapsTransform_;
        if (!swapchainDirty_ && suboptimalIgnored_++ == 0)
            AUREA_LOG_WARN("swapchain: SUBOPTIMAL sem mudanca na superficie; mantido");
    }
    if (swapchainDirty_ && surface_)
        return create_swapchain(surfaceDesc_.width, surfaceDesc_.height);
    return presentPending_ ? present_pending_image() : OkStatus;
}

Status Backend::end_frame() noexcept {
    return end_frame_impl(true);
}

Status Backend::discard_frame() noexcept {
    return end_frame_impl(false);
}

Status Backend::end_frame_impl(bool present) noexcept {
    if (!recordingStatus_.ok()) return recordingStatus_;
    if (!current_) return Status{Errc::InvalidState, "nenhum frame aberto"};
    FrameContext& f = *current_;
    commands_.end_render_pass();

    // Devolve à fila estrangeira os frames do decoder lidos neste frame.
    for (u64 id : f.externalAcquired) {
        Texture* t = textures_.get(id);
        if (!t || !t->acquiredThisFrame) continue;
        VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        b.srcAccessMask = 0;
        b.dstAccessMask = 0;
        b.oldLayout = t->layout;
        b.newLayout = t->layout;
        b.srcQueueFamilyIndex = graphicsFamily_;
        b.dstQueueFamilyIndex = foreign_family(hasForeignQueue_);
        b.image = t->image;
        b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        deviceFunctions_.vkCmdPipelineBarrier(f.cmd, VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                             VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0, nullptr, 0, nullptr, 1, &b);
        t->acquiredThisFrame = false;
        t->state = ResourceState::Undefined;
        t->layout = VK_IMAGE_LAYOUT_UNDEFINED;
    }

    Texture* back = imageAcquired_ ? textures_.get(swapTextures_[imageIndex_]) : nullptr;
    if (present && back && back->state != ResourceState::Present) {
        // Rede de segurança: o grafo termina a saída em Present; se nada
        // desenhou (layer vazia, erro), a imagem ainda precisa do layout certo.
        transition(f.cmd, *back, ResourceState::Present, back->state == ResourceState::Undefined);
    }
#if defined(AUREA_VK_HOST_PRESENT)
    // Quadro descartado não é publicado: a UI continua com o anterior.
    if (host_.acquired) {
        if (present) host_record_copy(f);
        host_.acquired = false;
    }
#endif
    if (f.queries && timersEnabled_) {
        deviceFunctions_.vkCmdWriteTimestamp(f.cmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, f.queries, 1);
        f.timersWritten = true;
    }
    if (const VkResult r = deviceFunctions_.vkEndCommandBuffer(f.cmd); r != VK_SUCCESS)
        return fail_recording(r, "vkEndCommandBuffer frame");

    const VkPipelineStageFlags waitStage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    // Export's final fence already permits dense 3D work for up to 120 s.
    // Intermediate fences must use the same allowance: the preview's 2 s
    // limit aborted Project 8 at frame 184 despite no device-loss result.
    // Share one finite deadline across all prefixes, rather than granting
    // another full timeout to every command buffer. Never drop samples.
    const auto submitDeadline = std::chrono::steady_clock::now()
        + std::chrono::seconds(f.offscreen ? 120 : 2);
    for (u32 batch = 0; batch < f.commandBufferCount; ++batch) {
        if (const VkResult r = deviceFunctions_.vkResetFences(device_, 1, &f.fence); r != VK_SUCCESS)
            return fail_recording(r, "vkResetFences frame batch");
        VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        si.commandBufferCount = 1;
        si.pCommandBuffers = &f.commandBuffers[batch];
        if (imageAcquireWait_ && batch == 0) {
            si.waitSemaphoreCount = 1;
            si.pWaitSemaphores = &f.acquired;
            si.pWaitDstStageMask = &waitStage;
        }
        const bool last = batch + 1 == f.commandBufferCount;
        if (present && imageAcquired_ && last) {
            si.signalSemaphoreCount = 1;
            si.pSignalSemaphores = &renderDone_[imageIndex_];
        }
        const VkResult r = deviceFunctions_.vkQueueSubmit(queue_, 1, &si, f.fence);
        if (r != VK_SUCCESS) return fail_recording(r, "vkQueueSubmit frame batch");
        f.submitted = true;
        lastSubmitted_ = &f;
        // Splitting recording alone still admits the entire temporal frame in
        // one driver job. Complete the prefix before admitting another batch;
        // only the final fence remains asynchronous for export readback.
        if (!last) {
            const auto remaining = std::chrono::duration_cast<std::chrono::nanoseconds>(
                submitDeadline - std::chrono::steady_clock::now()).count();
            const VkResult ready = remaining > 0
                ? deviceFunctions_.vkWaitForFences(device_, 1, &f.fence, VK_TRUE, static_cast<u64>(remaining))
                : VK_TIMEOUT;
            if (ready != VK_SUCCESS) return fail_recording(ready, "vkWaitForFences frame batch");
        }
    }
    current_ = nullptr;
    commands_.bind_frame(this, nullptr, VK_NULL_HANDLE);
    frameCursor_ = (frameCursor_ + 1) % framesInFlight_;
    f.submitted = true;
    lastSubmitted_ = &f;
#if defined(AUREA_VK_HOST_PRESENT)
    host_after_submit();
#endif

    imageAcquireWait_ = false;
    if (imageAcquired_ && !present) {
        // The presentation engine keeps the previously displayed picture.
        // Commands/fences still complete normally; the acquired image remains
        // ours until a later valid surface frame presents it, or resize/detach
        // destroys the swapchain after the existing device-idle barrier.
        heldImage_ = true;
        imageAcquired_ = false;
    }
    if (imageAcquired_) {
        imageAcquired_ = false;
        heldImage_ = false;
        presentPending_ = true;
        return present_pending_image();
    }
    return OkStatus;
}

Status Backend::present_pending_image() noexcept {
    VkPresentInfoKHR pi{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
    pi.waitSemaphoreCount = 1;
    pi.pWaitSemaphores = &renderDone_[imageIndex_];
    pi.swapchainCount = 1;
    pi.pSwapchains = &swapchain_;
    pi.pImageIndices = &imageIndex_;
    const VkResult result = deviceFunctions_.vkQueuePresentKHR(queue_, &pi);
    // On allocation failure Vulkan leaves both the image and its semaphore
    // untouched. Retry that exact present before acquiring/signaling again.
    if (result == VK_ERROR_OUT_OF_HOST_MEMORY || result == VK_ERROR_OUT_OF_DEVICE_MEMORY)
        return check(result, "vkQueuePresentKHR");
    presentPending_ = false;
    if (result == VK_SUCCESS) return OkStatus;
    if (result == VK_SUBOPTIMAL_KHR) {
        swapchainSuboptimal_ = true;
        return OkStatus;
    }
    swapchainDirty_ = true;
    if (result == VK_ERROR_OUT_OF_DATE_KHR) return OkStatus;
    (void)note_device_lost(result);
    return check(result, "vkQueuePresentKHR");
}

// =============================================================================
// Destruição adiada e sincronização
// =============================================================================
FrameContext* Backend::deferral_target() noexcept {
    if (current_) return current_;
    if (lastSubmitted_ && lastSubmitted_->submitted) return lastSubmitted_;
    return nullptr;
}

void Backend::defer_until_gpu_done(void (*fn)(void*), void* ctx) noexcept {
    if (!fn) return;
    // Outside a frame, a timed-out immediate upload is newer than the last
    // normal submission. Its resources cannot retire on that older fence.
    if (!current_ && !deviceLost_ && !pendingImmediate_.empty()) {
        pendingImmediate_.back().deferred.push_back(DeferredRelease{fn, ctx});
        return;
    }
    FrameContext* f = deferral_target();
    if (!f || deviceLost_) {
        // Nenhum trabalho de GPU pendente (ou o dispositivo morreu e nada mais
        // vai executar): liberar agora é seguro.
        fn(ctx);
        return;
    }
    f->deferred.push_back(DeferredRelease{fn, ctx});
}

void Backend::wait_idle() noexcept {
    if (!device_) return;
    deviceFunctions_.vkDeviceWaitIdle(device_);
    collect_immediate(true);
    for (u32 i = 0; i < framesInFlight_; ++i) {
        if (&frames_[i] == current_) continue;
        if (frames_[i].submitted) collect_timings(frames_[i]);
        run_deferred(frames_[i]);
    }
    allocator_.trim_empty_blocks();
}

// 1.0.9: só consulta (timeout 0), não recolhe nada: quem soltaria recursos é
// quem espera de verdade (wait_frame/poll_export_work/wait_idle).
bool Backend::has_pending_gpu_work() const noexcept {
    if (!device_ || deviceLost_) return false;
    if (current_) return true;
    for (u32 i = 0; i < framesInFlight_; ++i) {
        const FrameContext& f = frames_[i];
        if (f.submitted && f.fence
            && deviceFunctions_.vkWaitForFences(device_, 1, &f.fence, VK_TRUE, 0) == VK_TIMEOUT) return true;
    }
    for (const PendingImmediate& p : pendingImmediate_) {
        if (p.fence && deviceFunctions_.vkWaitForFences(device_, 1, &p.fence, VK_TRUE, 0) == VK_TIMEOUT) return true;
    }
    return false;
}

Status Backend::poll_export_work(Status* completedFailure) noexcept {
    if (completedFailure) *completedFailure = OkStatus;
    if (!device_) return Status{Errc::InvalidState, "backend nao inicializado"};
    if (deviceLost_) return Status{Errc::DeviceLost};
    if (current_) return Status{Errc::Timeout, "comandos GPU ainda em gravacao"};
    for (u32 i = 0; i < framesInFlight_; ++i) {
        const auto& frame = frames_[i];
        if (frame.submitted) {
            if (const Status status = wait_frame(frame.frameNumber, 0); !status.ok()) return status;
        }
    }
    // An immediate upload can be newer than last_submitted_frame(). Its own
    // command pool/staging must survive until its own fence is signaled.
    for (const auto& submission : pendingImmediate_) {
        const VkResult result = deviceFunctions_.vkWaitForFences(device_, 1, &submission.fence, VK_TRUE, 0);
        if (note_device_lost(result)) return Status{Errc::DeviceLost};
        if (result == VK_TIMEOUT) return Status{Errc::Timeout, "upload GPU do export pendente"};
        if (const Status status = check(result, "fence auxiliar do export"); !status.ok()) return status;
    }
    collect_immediate();
    if (pendingImmediate_.empty()) allocator_.trim_empty_blocks();
    return pendingImmediate_.empty() ? OkStatus : Status{Errc::Timeout};
}

u64 Backend::last_submitted_frame() const noexcept {
    return lastSubmitted_ && lastSubmitted_->submitted ? lastSubmitted_->frameNumber : 0;
}

Status Backend::wait_frame(u64 frameNumber, u64 timeoutNs) noexcept {
    if (!device_) return Status{Errc::InvalidState, "backend nao inicializado"};
    if (deviceLost_) return Status{Errc::DeviceLost, "dispositivo perdido"};
    collect_immediate();
    for (u32 i = 0; i < framesInFlight_; ++i) {
        FrameContext& f = frames_[i];
        if (&f == current_ || !f.submitted || f.frameNumber != frameNumber) continue;
        const VkResult w = deviceFunctions_.vkWaitForFences(device_, 1, &f.fence, VK_TRUE, timeoutNs);
        if (note_device_lost(w)) return Status{Errc::DeviceLost, "fence"};
        if (w == VK_TIMEOUT) return Status{Errc::Timeout, "GPU atrasada"};
        const Status status = check(w, "vkWaitForFences");
        if (!status.ok()) return status;
        collect_immediate();
        // One queue: this fence also covers earlier submissions. Release
        // decoder image leases now, even if export cannot submit another frame.
        for (u32 j = 0; j < framesInFlight_; ++j) {
            FrameContext& done = frames_[j];
            if (&done != current_ && done.submitted && done.frameNumber <= frameNumber)
                run_deferred(done);
        }
        allocator_.trim_empty_blocks();
        return OkStatus;
    }
    return OkStatus;
}

GpuMemoryStats Backend::memory_stats() const noexcept {
    GpuMemoryStats s;
    s.reservedBytes = allocator_.reserved_bytes();
    s.usedBytes = allocator_.used_bytes();
    s.blockCount = allocator_.block_count();
    s.allocationCount = allocator_.allocation_count();
    s.textureCount = textures_.count();
    s.bufferCount = buffers_.count();
    s.uploadBytesThisFrame = uploadBytesFrame_;
    return s;
}

} // namespace aurea::vk
