#if defined(AUREA_TEST_VULKAN) && !defined(AUREA_TEST_GLES)
namespace {
// Conta os objetos do driver que o motor deixa vivos, sem trocar o que ele faz.
struct GrowthProbe {
    vk::Backend& backend;
    vk::DeviceDispatch saved;
    i64 framebuffers = 0, pools = 0, images = 0;
    u64 createdFramebuffers = 0, sets = 0, memory = 0, renderPasses = 0;
    bool failFramebuffers = false;
    inline static GrowthProbe* active = nullptr;
    explicit GrowthProbe(vk::Backend& b) : backend(b), saved(b.device_dispatch()) {
        active = this;
        auto& d = b.device_dispatch();
        d.vkCreateFramebuffer = [](VkDevice dev, const VkFramebufferCreateInfo* i, const VkAllocationCallbacks* a, VkFramebuffer* o) -> VkResult {
            if (active->failFramebuffers) { *o = VK_NULL_HANDLE; return VK_ERROR_OUT_OF_HOST_MEMORY; }
            const VkResult r = active->saved.vkCreateFramebuffer(dev, i, a, o);
            if (r == VK_SUCCESS) { ++active->framebuffers; ++active->createdFramebuffers; }
            return r;
        };
        d.vkDestroyFramebuffer = [](VkDevice dev, VkFramebuffer f, const VkAllocationCallbacks* a) {
            if (f) --active->framebuffers;
            active->saved.vkDestroyFramebuffer(dev, f, a);
        };
        d.vkCreateImage = [](VkDevice dev, const VkImageCreateInfo* i, const VkAllocationCallbacks* a, VkImage* o) -> VkResult {
            const VkResult r = active->saved.vkCreateImage(dev, i, a, o);
            if (r == VK_SUCCESS) ++active->images;
            return r;
        };
        d.vkDestroyImage = [](VkDevice dev, VkImage image, const VkAllocationCallbacks* a) {
            if (image) --active->images;
            active->saved.vkDestroyImage(dev, image, a);
        };
        d.vkCreateDescriptorPool = [](VkDevice dev, const VkDescriptorPoolCreateInfo* i, const VkAllocationCallbacks* a, VkDescriptorPool* o) -> VkResult {
            const VkResult r = active->saved.vkCreateDescriptorPool(dev, i, a, o);
            if (r == VK_SUCCESS) ++active->pools;
            return r;
        };
        d.vkDestroyDescriptorPool = [](VkDevice dev, VkDescriptorPool p, const VkAllocationCallbacks* a) {
            if (p) --active->pools;
            active->saved.vkDestroyDescriptorPool(dev, p, a);
        };
        d.vkAllocateDescriptorSets = [](VkDevice dev, const VkDescriptorSetAllocateInfo* i, VkDescriptorSet* o) -> VkResult {
            const VkResult r = active->saved.vkAllocateDescriptorSets(dev, i, o);
            if (r == VK_SUCCESS) ++active->sets;
            return r;
        };
    }
    ~GrowthProbe() {
        backend.wait_idle();
        auto& d = backend.device_dispatch();
        d.vkCreateImage = saved.vkCreateImage;
        d.vkDestroyImage = saved.vkDestroyImage;
        d.vkCreateFramebuffer = saved.vkCreateFramebuffer;
        d.vkDestroyFramebuffer = saved.vkDestroyFramebuffer;
        d.vkCreateDescriptorPool = saved.vkCreateDescriptorPool;
        d.vkDestroyDescriptorPool = saved.vkDestroyDescriptorPool;
        d.vkAllocateDescriptorSets = saved.vkAllocateDescriptorSets;
        active = nullptr;
    }
};

// `groups` grupos 3D com chão espelhado, contato e sombra: os mesmos passes da
// cena que derruba a Adreno (Ground.cpp + SceneRenderer.cpp).
FrameSnapshot growth_scene(const std::shared_ptr<const scene3d::SceneAsset>& source, u32 groups) {
    FrameSnapshot snapshot; snapshot.compWidth = 320; snapshot.compHeight = 180;
    snapshot.background = Vec4{};
    for (u32 g = 0; g < groups; ++g) {
        auto scene = test_fixtures::morph_sharing::frame(source, 0, false, true);
        scene.shadow.mapResolution = 256;
        for (auto& instance : scene.instances)
            instance.assetKey = static_cast<u64>(reinterpret_cast<std::uintptr_t>(instance.asset.get()));
        snapshot.scenes.push_back(std::move(scene));
        RenderLayer layer; layer.source.kind = LayerSource::Kind::Scene3D;
        layer.source.sceneGroup = g; layer.source.width = 320; layer.source.height = 180;
        snapshot.layers.push_back(std::move(layer)); snapshot.plans.emplace_back();
    }
    return snapshot;
}
}

AUREA_TEST(VulkanGrowthGpu, SceneFramebuffersStayBoundedWhileThePoolShuffles) {
    AUREA_REQUIRE_GPU();
    Gpu fresh(false, false); AUREA_CHECK(fresh.ok); if (!fresh.ok) return;
    GrowthProbe probe(fresh.backend);
    RenderSettings settings; settings.dither = false; settings.gpuTimers = false;
    settings.heavyExplicit = true; settings.heavy = HeavyQuality::full(); settings.heavy.msaaSamples = 4;
    const auto source = test_fixtures::morph_sharing::asset(0);
    OffscreenTarget target{fresh.target(320, 180), 320, 180};
    i64 worst = 0;
    for (u32 frame = 0; frame < 360; ++frame) {
        // Camadas entram e saem: o conjunto de alvos do quadro muda e o pool
        // devolve as mesmas texturas em outra ordem.
        const u32 groups = frame < 90 ? 3 : 1 + (frame * 7 + frame / 3) % 4;
        auto snapshot = growth_scene(source, groups);
        FrameStats stats; RenderTimings timings;
        const u64 sets = probe.sets, created = probe.createdFramebuffers;
        AUREA_CHECK(fresh.renderer.render(snapshot, settings, &target, stats, timings).ok());
        worst = std::max(worst, probe.framebuffers);
        if (frame % 40 == 0 || frame == 359)
            std::printf("\n    quadro %u: grupos=%u framebuffers vivos=%lld criados no quadro=%llu total=%llu conjuntos=%llu pools=%lld",
                frame, groups, static_cast<long long>(probe.framebuffers), static_cast<unsigned long long>(probe.createdFramebuffers - created),
                static_cast<unsigned long long>(probe.createdFramebuffers), static_cast<unsigned long long>(probe.sets - sets), static_cast<long long>(probe.pools));
    }
    std::printf("\n");
    AUREA_CHECK(worst <= 32);   // 19 medidos: trocar camadas não acumula framebuffers
}

// O pool devolve as mesmas texturas em outra combinação a cada quadro. As
// combinações não podem acumular enquanto as texturas vivem (cada uma custa
// memória e mapeamentos no driver) e trocar só o load op não cria outra.
AUREA_TEST(VulkanGrowthGpu, AttachmentCombinationsAreCapped) {
    AUREA_REQUIRE_GPU();
    Gpu fresh(false, false); AUREA_CHECK(fresh.ok); if (!fresh.ok) return;
    auto& b = fresh.backend;
    GrowthProbe probe(b);
    constexpr u32 kTextures = 12;
    std::array<TextureHandle, kTextures> first{}, second{}, depth{};
    for (u32 i = 0; i < kTextures; ++i) {
        TextureDesc d; d.width = d.height = 16; d.format = SurfaceFormat::RGBA16F;
        d.sampled = d.renderTarget = d.transferSrc = true;
        auto one = b.create_texture(d), two = b.create_texture(d);
        d.format = SurfaceFormat::Depth32F; d.transferSrc = false;
        auto three = b.create_texture(d);
        AUREA_CHECK(one.ok() && two.ok() && three.ok());
        if (!one.ok() || !two.ok() || !three.ok()) return;
        first[i] = *one; second[i] = *two; depth[i] = *three;
    }
    i64 worst = 0;
    for (u32 round = 0; round < 2; ++round)
        for (u32 pair = 0; pair < kTextures * kTextures; ++pair) {
            const u32 a = pair % kTextures, c = pair / kTextures;
            FrameBegin frame;
            AUREA_CHECK(b.begin_offscreen_frame(frame).ok()); if (!frame.commands) return;
            auto& cmds = *frame.commands;
            for (const LoadOp load : {LoadOp::Clear, LoadOp::Load}) {
                cmds.barrier(first[a], ResourceState::ColorAttachment, load == LoadOp::Clear);
                cmds.barrier(second[c], ResourceState::ColorAttachment, load == LoadOp::Clear);
                cmds.barrier(depth[c], ResourceState::DepthAttachment, load == LoadOp::Clear);
                RenderPassBegin mrt; mrt.color = first[a]; mrt.color1 = second[c]; mrt.load = load;
                mrt.clear[0] = 0.25f; mrt.clear[3] = 1.0f;
                cmds.begin_render_pass(mrt); cmds.end_render_pass();
                RenderPassBegin solid; solid.color = first[a]; solid.depth = depth[c];
                solid.load = LoadOp::Load; solid.depthLoad = load; solid.storeDepth = true;
                cmds.begin_render_pass(solid); cmds.end_render_pass();
            }
            AUREA_CHECK(b.end_frame().ok());
            worst = std::max(worst, probe.framebuffers);
        }
    std::printf("\n    framebuffers: pior=%lld criados=%llu para %u combinacoes\n", static_cast<long long>(worst),
        static_cast<unsigned long long>(probe.createdFramebuffers), kTextures * kTextures * 2);
    AUREA_CHECK(worst <= 48 + 4 * kTextures + 8);   // os dois tetos + os que esperam a cerca
    // Depois de despejos e recriações o alvo continua certo.
    std::array<u16, 16 * 16 * 4> pixels{};
    AUREA_CHECK(b.read_texture(first[0], pixels.data(), 16 * 8).ok());
    AUREA_CHECK_EQ(pixels[0], scene3d::float_to_half(0.25f));
    AUREA_CHECK_EQ(pixels[3], scene3d::float_to_half(1.0f));
    for (u32 i = 0; i < kTextures; ++i) { b.destroy_texture(first[i]); b.destroy_texture(second[i]); b.destroy_texture(depth[i]); }
}

// O driver sem memória para o framebuffer: o quadro sai como erro (e o motor
// recria a GPU) em vez de sair incompleto e como sucesso.
AUREA_TEST(VulkanGrowthGpu, AFramebufferThatFailsFailsTheFrame) {
    AUREA_REQUIRE_GPU();
    Gpu fresh(false, false); AUREA_CHECK(fresh.ok); if (!fresh.ok) return;
    auto& b = fresh.backend;
    TextureDesc d; d.width = d.height = 16; d.format = SurfaceFormat::RGBA16F; d.sampled = d.renderTarget = true;
    const auto color = b.create_texture(d);
    AUREA_CHECK(color.ok()); if (!color.ok()) return;
    GrowthProbe probe(b);
    probe.failFramebuffers = true;
    FrameBegin frame;
    AUREA_CHECK(b.begin_offscreen_frame(frame).ok()); if (!frame.commands) return;
    frame.commands->barrier(*color, ResourceState::ColorAttachment, true);
    RenderPassBegin pass; pass.color = *color;
    frame.commands->begin_render_pass(pass);
    frame.commands->draw(3);
    frame.commands->end_render_pass();
    AUREA_CHECK(!b.end_frame().ok());
    AUREA_CHECK(b.requires_reinitialization());
    AUREA_CHECK(!b.is_device_lost());
}

// A GPU recriada zera o contador do backend; o do motor (o do prepare) segue de
// onde estava. A textura de cada quadro da curva animada tem de sair do mesmo
// jeito: antes ela envelhecia pelo contador do backend e nenhuma saía.
AUREA_TEST(VulkanGrowthGpu, PerFrameTexturesLeaveWhenTheBackendClockRestarts) {
    AUREA_REQUIRE_GPU();
    Scene s(32, 32);
    const LayerId id = s.solid(32, 32, Vec4{0.5f, 0.5f, 0.5f, 1}, 16, 16);
    (void)s.add_effect(id, effect_keys::kCurves);
    Gpu fresh(false, false); AUREA_CHECK(fresh.ok); if (!fresh.ok) return;
    GrowthProbe probe(fresh.backend);
    RenderSettings settings; settings.dither = false; settings.gpuTimers = false;
    OffscreenTarget target{fresh.target(32, 32), 32, 32};
    i64 worst = 0;
    for (u32 frame = 0; frame < 900; ++frame) {
        s.comp->layer(id)->effects[0].curves[0].channel[0] = {{0.0f, frame / 1000.0f}, {1.0f, 1.0f}};
        FrameSnapshot snapshot; FrameStats stats; RenderTimings timings;
        fresh.renderer.prepare(*s.comp, s.project, FrameIndex{0}, nullptr, nullptr, nullptr, settings,
                               100'000 + frame, 0, DecodeMode::Still, 1.0f, snapshot);
        AUREA_CHECK(fresh.renderer.render(snapshot, settings, &target, stats, timings).ok());
        worst = std::max(worst, probe.images);
    }
    std::printf("\n    imagens vivas no pior quadro: %lld de 900 curvas\n", static_cast<long long>(worst));
    AUREA_CHECK(worst > 200);   // a curva muda a textura a cada quadro
    AUREA_CHECK(worst < 450);   // 240 quadros de folga + 120 entre varreduras
}
#endif
