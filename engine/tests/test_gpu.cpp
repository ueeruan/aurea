// =============================================================================
//  Testes visuais na GPU REAL (Vulkan do host), com os MESMOS shaders SPIR-V e
//  o MESMO backend do Android.
//
//  Três tipos de verificação:
//    1. ANALÍTICA — o resultado calculado à mão (exposição dobra a luz, a cópia
//       central do Motion Tile é idêntica à layer, NV12 BT.709 limitado dá o
//       vermelho exato...). Tolerância numérica pequena.
//    2. PROPRIEDADE — o que tem de valer para qualquer entrada (blur conserva
//       energia, é simétrico; o Motion Tile cobre o quadro inteiro).
//    3. GOLDEN FRAME — o PNG esperado em tests/golden. Se um shader mudar e o
//       resultado mudar, o teste acusa. Regerar: AUREA_UPDATE_GOLDENS=1.
//
//  Sem GPU Vulkan no host, os testes avisam e passam vazios (o CI sem GPU roda
//  o resto).
// =============================================================================
#include "../src/render/EffectThumbnails.hpp"
#include "../src/hyper/neural/NeuralRetime.hpp"
#include "TestFramework.hpp"
#include "Slice.hpp"

#if defined(AUREA_TEST_VULKAN)

#include "CaptureRetry.hpp"
#include "ImageIO.hpp"
#include "SyntheticVideo.hpp"
#include "CapturedExportProof.hpp"
#include "RgbaVideoFixture.hpp"
#include "P010VideoFixture.hpp"
#include "ModelTextureFixtures.hpp"
#if defined(AUREA_TEST_GLES)
#include "GlesBackend.hpp"
namespace aurea { namespace vk = gles; }
#else
#include "VulkanBackend.hpp"
#endif

#include "aurea/Engine.hpp"
#include "aurea/effects/AreaDeepLight.hpp"
#include "aurea/effects/EffectGraph.hpp"
#include "aurea/effects/ExtrudeReference.hpp"
#include "aurea/effects/GlitchifyReference.hpp"
#include "aurea/effects/SmearReference.hpp"
#include "aurea/ai/RotoMatte.hpp"
#include "aurea/tracking/CameraTracker.hpp"
#include "aurea/media/YuvLayout.hpp"
#include "aurea/effects/MotionTile.hpp"
#include "aurea/effects/RandomEdits.hpp"
#include "aurea/effects/Particular.hpp"
#include "aurea/project/AeImport.hpp"
#include "aurea/project/Presets.hpp"
#include "aurea/project/Project.hpp"
#include "aurea/project/Serialization.hpp"
#include "aurea/render/MaskRaster.hpp"
#include "aurea/render/Renderer.hpp"
#include "aurea/audio/AudioEffects.hpp"
#include "aurea/text/Text.hpp"
#include "aurea/text/TextAnimator.hpp"
#include "aurea/text/TextTransform.hpp"
#include "aurea/render/ParticleExtras.hpp"
#include "aurea/scene3d/StudioEnvironment.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <fstream>
#include <filesystem>
#include <iterator>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <sstream>
#include <thread>
#include <unordered_map>
#include <utility>

using namespace aurea;
using namespace aurea::test;

namespace aurea::ai {
struct DepthMapGpuTestAccess {
    static std::unique_lock<std::mutex> block_inference(DepthMapService& service) {
        return std::unique_lock<std::mutex>(service.work_);
    }
};
}

namespace {

// -----------------------------------------------------------------------------
// Utilidades de cor
// -----------------------------------------------------------------------------
f32 half_to_float(u16 h) {
    const u32 sign = (h & 0x8000u) << 16;
    u32 exp = (h >> 10) & 0x1F;
    u32 mant = h & 0x3FF;
    u32 bits;
    if (exp == 0) {
        if (mant == 0) bits = sign;
        else {
            exp = 127 - 15 + 1;
            while (!(mant & 0x400)) { mant <<= 1; --exp; }
            mant &= 0x3FF;
            bits = sign | (exp << 23) | (mant << 13);
        }
    } else if (exp == 31) {
        bits = sign | 0x7F800000u | (mant << 13);
    } else {
        bits = sign | ((exp + 127 - 15) << 23) | (mant << 13);
    }
    f32 f;
    std::memcpy(&f, &bits, 4);
    return f;
}

f32 srgb_decode(f32 c) { return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f); }
f32 srgb_encode(f32 c) {
    c = std::fmax(0.0f, c);
    return c <= 0.0031308f ? c * 12.92f : 1.055f * std::pow(c, 1.0f / 2.4f) - 0.055f;
}

struct FloatImage {
    u32 width = 0, height = 0;
    std::vector<f32> px;   // RGBA linear pré-multiplicado
    [[nodiscard]] const f32* at(u32 x, u32 y) const { return &px[(static_cast<usize>(y) * width + x) * 4]; }
    [[nodiscard]] Vec4 v(u32 x, u32 y) const { const f32* p = at(x, y); return Vec4{p[0], p[1], p[2], p[3]}; }
    [[nodiscard]] Vec4 mean() const {
        f64 s[4] = {0, 0, 0, 0};
        for (usize i = 0; i < px.size(); i += 4) for (int c = 0; c < 4; ++c) s[c] += px[i + c];
        const f64 n = static_cast<f64>(px.size() / 4);
        return Vec4{static_cast<f32>(s[0] / n), static_cast<f32>(s[1] / n), static_cast<f32>(s[2] / n),
                    static_cast<f32>(s[3] / n)};
    }
    [[nodiscard]] Image8 encoded() const {
        Image8 out;
        out.width = width;
        out.height = height;
        out.rgba.resize(px.size());
        for (usize i = 0; i < px.size(); i += 4) {
            for (int c = 0; c < 3; ++c) {
                out.rgba[i + c] = static_cast<u8>(std::lround(std::fmin(1.0f, srgb_encode(px[i + c])) * 255.0f));
            }
            out.rgba[i + 3] = 255;
        }
        return out;
    }
};

bool near4(Vec4 a, Vec4 b, f32 tol) {
    const bool ok = std::fabs(a.x - b.x) <= tol && std::fabs(a.y - b.y) <= tol && std::fabs(a.z - b.z) <= tol
                 && std::fabs(a.w - b.w) <= tol;
    if (!ok) {
        std::printf("\n    obtido (%.4f %.4f %.4f %.4f) esperado (%.4f %.4f %.4f %.4f)", a.x, a.y, a.z, a.w,
                    b.x, b.y, b.z, b.w);
    }
    return ok;
}

// -----------------------------------------------------------------------------
// GPU compartilhada entre os testes (subir o Vulkan uma vez só).
// -----------------------------------------------------------------------------
struct Gpu {
    vk::Backend backend;
    EffectRegistry effects;
    Renderer renderer;
    bool ok = false;
    std::unordered_map<u64, TextureHandle> targets;

    explicit Gpu(bool conservative = false, bool validation = true) {
        BackendConfig cfg;
        cfg.conservativeVulkan = conservative;
        cfg.enableValidation = validation;   // com a camada instalada, erros de uso aparecem no log
        cfg.framesInFlight = 2;
        const Status initialized = backend.initialize(cfg);
        if (!initialized.ok()) {
            std::printf("backend initialization failed: %s (%.*s) ", to_string(initialized.code()).data(),
                        static_cast<int>(initialized.detail().size()), initialized.detail().data());
            return;
        }
        register_builtin_effects(effects);
        ok = renderer.initialize(backend, effects).ok();
    }
    ~Gpu() {
        backend.wait_idle();
        for (auto& [k, t] : targets) backend.destroy_texture(t);
        renderer.shutdown();
        backend.shutdown();
    }

    TextureHandle target(u32 w, u32 h) {
        const u64 key = (static_cast<u64>(w) << 32) | h;
        if (auto it = targets.find(key); it != targets.end()) return it->second;
        TextureDesc d;
        d.width = w;
        d.height = h;
        d.format = SurfaceFormat::RGBA16F;
        d.renderTarget = true;
        d.sampled = true;
        d.transferSrc = true;
        auto t = backend.create_texture(d);
        targets[key] = *t;
        return *t;
    }
};

Gpu& gpu() {
    static Gpu g;
    return g;
}

#if !defined(AUREA_TEST_GLES)
AUREA_TEST(Regression2130, VulkanReturnsEmptySlabsAndPreservesLiveAllocations) {
    auto& g = gpu();
    AUREA_CHECK(g.ok); if (!g.ok) return;
    auto& b = g.backend;
    b.wait_idle();
    const auto baseUsed = b.allocator().used_bytes();
    const auto baseReserved = b.allocator().reserved_bytes();
    // 512px stays suballocated with 4 MiB slabs; 1024px exercises the exact
    // dedicated path too. Keep live neighbors while middle slabs are trimmed.
    for (const u32 side : {512u, 1024u}) for (int round=0; round<4; ++round) {
        std::vector<TextureHandle> textures;
        TextureDesc d; d.width=side; d.height=side; d.format=SurfaceFormat::RGBA8; d.sampled=true;
        for (int i=0; i<40; ++i) {
            auto t=b.create_texture(d); AUREA_CHECK(t.ok());
            if (t.ok()) textures.push_back(*t);
        }
        const auto peak=b.allocator().reserved_bytes();
        for (usize i=1; i+1<textures.size(); ++i) b.destroy_texture(textures[i]);
        b.wait_idle();
        AUREA_CHECK(b.allocator().reserved_bytes()<peak);
        // Allocate after trimming a middle slab: surviving allocations still
        // carry the same block indices, and released slots may now be reused.
        auto replacement=b.create_texture(d); AUREA_CHECK(replacement.ok());
        if (replacement.ok()) b.destroy_texture(*replacement);
        if (!textures.empty()) b.destroy_texture(textures.front());
        if (textures.size()>1) b.destroy_texture(textures.back());
        b.wait_idle();
        AUREA_CHECK_EQ(b.allocator().used_bytes(),baseUsed);
        AUREA_CHECK_EQ(b.allocator().reserved_bytes(),baseReserved);
    }
}

// vivo V2026 (PowerVR GE8320): o export sobe um renderer próprio e repetia no
// compilador do driver cada módulo e pipeline que a prévia já tinha — o
// "Preparando" não saía nem para um PNG. Agora é o MESMO objeto do driver.
AUREA_TEST(Regression2185, SecondRendererReusesTheDriverShadersAndPipelines) {
    auto& g = gpu();
    AUREA_CHECK(g.ok); if (!g.ok) return;
    auto& b = g.backend;
    AUREA_CHECK(b.defer_shader_creation());
    const u32 errors = vk::Backend::validation_errors();
    const usize baseShaders = b.shared_shader_count(), basePipelines = b.shared_pipeline_count();
    const PipelineKey keys[] = {
        PipelineKey::fullscreen(ShaderId::common_copy_frag, SurfaceFormat::RGBA8),
        PipelineKey::fullscreen(ShaderId::shape_shape_frag, SurfaceFormat::RGBA16F),
        PipelineKey::graphics(ShaderId::composite_layer_vert, ShaderId::composite_layer_frag, SurfaceFormat::RGBA16F,
                              true, BlendMode::Add),
    };
    ShaderLibrary preview, exporter;
    AUREA_CHECK(preview.initialize(b).ok());
    AUREA_CHECK(exporter.initialize(b).ok());
    AUREA_CHECK_EQ(preview.prewarm(keys, 3), 3u);
    const usize shaders = b.shared_shader_count(), pipelines = b.shared_pipeline_count();
    AUREA_CHECK(shaders >= baseShaders && pipelines >= basePipelines);
    AUREA_CHECK_EQ(exporter.prewarm(keys, 3), 3u);
    AUREA_CHECK_EQ(b.shared_shader_count(), shaders);       // nenhum módulo novo no driver
    AUREA_CHECK_EQ(b.shared_pipeline_count(), pipelines);   // nenhum pipeline novo no driver
    for (const PipelineKey& key : keys) {
        const auto a = preview.pipeline(key), c = exporter.pipeline(key);
        AUREA_CHECK(a.ok() && c.ok());
        if (!a.ok() || !c.ok()) continue;
        AUREA_CHECK(!(*a == *c));
        AUREA_CHECK(b.pipeline(a->id) && b.pipeline(c->id) && b.pipeline(a->id)->pipeline == b.pipeline(c->id)->pipeline);
    }
    // Outra variante de blend é outro pipeline (a identidade inclui o estado).
    const auto normal = exporter.pipeline(PipelineKey::graphics(ShaderId::composite_layer_vert,
        ShaderId::composite_layer_frag, SurfaceFormat::RGBA16F, true, BlendMode::Normal));
    const auto add = exporter.pipeline(keys[2]);
    AUREA_CHECK(normal.ok() && add.ok());
    if (normal.ok() && add.ok()) AUREA_CHECK(b.pipeline(normal->id)->pipeline != b.pipeline(add->id)->pipeline);
    // A prévia sai primeiro: o export continua com o objeto vivo.
    preview.shutdown();
    if (const auto c = exporter.pipeline(keys[1]); c.ok()) {
        AUREA_CHECK(b.pipeline(c->id) && b.pipeline(c->id)->pipeline != VK_NULL_HANDLE);
    }
    exporter.shutdown();
    b.wait_idle();
    AUREA_CHECK_EQ(b.shared_shader_count(), baseShaders);
    AUREA_CHECK_EQ(b.shared_pipeline_count(), basePipelines);
    AUREA_CHECK_EQ(vk::Backend::validation_errors(), errors);
}
#endif

#define AUREA_REQUIRE_GPU()                                            \
    do {                                                               \
        if (!gpu().ok) {                                               \
            std::printf("(sem GPU Vulkan: pulado) ");                  \
            return;                                                    \
        }                                                              \
    } while (0)

// -----------------------------------------------------------------------------
// Cena de teste
// -----------------------------------------------------------------------------
struct Scene {
    Project project;
    Composition* comp = nullptr;
    std::unordered_map<u64, ImagePixels> images;
    std::unique_ptr<SyntheticFactory> factory;
    MediaManager media;

    Scene(u32 w, u32 h, f64 fps = 30.0) {
        auto p = Project::create_new(w, h, fps, "gpu");
        project = std::move(*p);
        comp = project.timeline().composition(project.timeline().root());
        comp->set_background(Color{0, 0, 0, 1});
        comp->set_duration(FrameIndex{300});
        // Projeto novo: o renderer solta as texturas do anterior (como o
        // Engine faz em new_project).
        gpu().renderer.release_project_resources();
    }

    static const ImagePixels* lookup(void* self, AssetId id) {
        auto* s = static_cast<Scene*>(self);
        auto it = s->images.find(id.pack());
        return it == s->images.end() ? nullptr : &it->second;
    }

    LayerId image(ImagePixels px, f32 x, f32 y, f32 scale = 1.0f) {
        Asset a;
        a.kind = AssetKind::Image;
        const AssetId aid = project.add_asset(std::move(a));
        const u32 w = px.width, h = px.height;
        images[aid.pack()] = std::move(px);
        const LayerId id = comp->add_layer(LayerKind::Image, "img");
        Layer* l = comp->layer(id);
        l->source = aid;
        l->transform.anchor = Vec3{w * 0.5f, h * 0.5f, 0};
        l->transform.position = Vec3{x, y, 0};
        l->transform.scale = Vec3{scale, scale, 1};
        return id;
    }

    LayerId solid(f32 w, f32 h, Vec4 color, f32 x, f32 y) {
        const LayerId id = comp->add_layer(LayerKind::Shape, "solido");
        Layer* l = comp->layer(id);
        l->shape.bounds = Rect{0, 0, w, h};
        l->shape.fillColor = color;
        l->transform.anchor = Vec3{w * 0.5f, h * 0.5f, 0};
        l->transform.position = Vec3{x, y, 0};
        return id;
    }

    LayerId video(const SyntheticConfig& cfg, f32 x, f32 y, f32 scale = 1.0f) {
        factory = std::make_unique<SyntheticFactory>(cfg);
        media.set_factory(factory.get());
        Asset a;
        a.kind = AssetKind::Video;
        a.video.width = cfg.width;
        a.video.height = cfg.height;
        a.video.fps = cfg.fps;
        const AssetId aid = project.add_asset(std::move(a));
        const LayerId id = comp->add_layer(LayerKind::Video, "video");
        Layer* l = comp->layer(id);
        l->source = aid;
        l->end = FrameIndex{static_cast<i64>(cfg.frameCount)};
        l->transform.anchor = Vec3{cfg.width * 0.5f, cfg.height * 0.5f, 0};
        l->transform.position = Vec3{x, y, 0};
        l->transform.scale = Vec3{scale, scale, 1};
        return id;
    }

    EffectInstance& add_effect(LayerId id, const char* key) {
        Layer* l = comp->layer(id);
        EffectInstance e;
        e.id = l->alloc_effect_id();
        e.type = effect_type_id(key);
        initialize_instance(e, *gpu().effects.params(e.type));
        l->effects.push_back(std::move(e));
        return l->effects.back();
    }

    /// Renderiza o instante `t` fora da tela e lê a composição de volta.
    FloatImage render(FrameIndex t = FrameIndex{0}, u32 den = 1, bool finalQuality = false,
                      SceneEditorView editor = {}, u32 outputMultiplier = 1) {
        Gpu& g = gpu();
        RenderSettings rs;
        rs.previewDenominator = den;
        rs.dither = false;
        rs.gpuTimers = true;
        rs.finalQuality = finalQuality;
        rs.sceneEditor = editor;
        FrameSnapshot snap;
        static u64 frame = 0;
        const u32 w = std::max(1u, comp->width() * outputMultiplier / den);
        const u32 h = std::max(1u, comp->height() * outputMultiplier / den);
        OffscreenTarget off{g.target(w, h), w, h};
        FrameStats stats;
        RenderTimings timings;
        Status s = OkStatus;
        // Como o motor (render_offscreen): o quadro final a que ainda falta um vizinho no tempo sai
        // marcado como incompleto e é refeito (357615535, 1.1.4; antes o prepare já o contava).
        for (int round = 0; round < 300; ++round) {
            for (int attempt = 0; attempt < 1500; ++attempt) {
                g.renderer.prepare(*comp, project, t, &media, &Scene::lookup, this, rs, ++frame, 0,
                                   DecodeMode::Still, 1.0f, snap);
                if (snap.missingVideoFrames == 0 && snap.staleVideoFrames == 0) break;
                for (RenderLayer& l : snap.layers) l.source.frame.reset();
                std::this_thread::sleep_for(std::chrono::milliseconds(2));
            }
            s = g.renderer.render(snap, rs, &off, stats, timings);
            if (!finalQuality || !s.ok() || !g.renderer.take_incomplete()) break;   // na prévia, quem lê é o teste
            g.backend.wait_idle();
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        if (!s.ok()) std::printf("    render offscreen: %s\n", std::string(s.message()).c_str());
        AUREA_CHECK_MSG(s.ok(), "render offscreen falhou");
        g.backend.wait_idle();
        std::vector<u16> half(static_cast<usize>(w) * h * 4);
        AUREA_CHECK(g.backend.read_texture(off.texture, half.data(), w * 8).ok());
        FloatImage img;
        img.width = w;
        img.height = h;
        img.px.resize(half.size());
        for (usize i = 0; i < half.size(); ++i) img.px[i] = half_to_float(half[i]);
        return img;
    }
};

ImagePixels uniform_image(u32 w, u32 h, u8 r, u8 g, u8 b, u8 a = 255) {
    ImagePixels px;
    px.width = w;
    px.height = h;
    px.rgba.resize(static_cast<usize>(w) * h * 4);
    for (usize i = 0; i < px.rgba.size(); i += 4) {
        px.rgba[i] = r; px.rgba[i + 1] = g; px.rgba[i + 2] = b; px.rgba[i + 3] = a;
    }
    return px;
}

/// Quadrantes vermelho/verde/azul/branco — orientação e posição visíveis.
ImagePixels quadrants(u32 w, u32 h) {
    ImagePixels px = uniform_image(w, h, 0, 0, 0);
    for (u32 y = 0; y < h; ++y) {
        for (u32 x = 0; x < w; ++x) {
            u8* p = &px.rgba[(static_cast<usize>(y) * w + x) * 4];
            const bool right = x >= w / 2, bottom = y >= h / 2;
            p[0] = (!right && !bottom) || (right && bottom) ? 255 : 0;
            p[1] = right ? 255 : 0;
            p[2] = bottom ? 255 : 0;
        }
    }
    return px;
}

/// Imagem de referência dos golden frames: degradês, disco e linhas finas
/// (bordas afiadas denunciam reamostragem errada).
ImagePixels reference_image(u32 w, u32 h) {
    ImagePixels px = uniform_image(w, h, 0, 0, 0);
    for (u32 y = 0; y < h; ++y) {
        for (u32 x = 0; x < w; ++x) {
            u8* p = &px.rgba[(static_cast<usize>(y) * w + x) * 4];
            p[0] = static_cast<u8>(x * 255 / (w - 1));
            p[1] = static_cast<u8>(y * 255 / (h - 1));
            p[2] = 64;
            const f32 dx = static_cast<f32>(x) - w * 0.5f, dy = static_cast<f32>(y) - h * 0.5f;
            if (dx * dx + dy * dy < (h * 0.25f) * (h * 0.25f)) { p[0] = p[1] = p[2] = 255; }
            if (x % 16 == 0 || y % 16 == 0) { p[0] = p[1] = p[2] = 20; }
        }
    }
    return px;
}

/// Golden: compara com tests/golden/<nome>.png (tolerância de reamostragem
/// entre GPUs), ou regera com AUREA_UPDATE_GOLDENS=1.
void check_golden(const char* name, const FloatImage& img) {
    const Image8 actual = img.encoded();
    const std::string path = std::string(AUREA_GOLDEN_DIR) + "/" + name + ".png";
    const char* update = std::getenv("AUREA_UPDATE_GOLDENS");
    if (update && *update == '1') {
        AUREA_CHECK(write_png(path, actual));
        return;
    }
    Image8 expected;
    if (!read_png(path, expected)) {
        AUREA_CHECK_MSG(false, "golden ausente (rode com AUREA_UPDATE_GOLDENS=1)");
        return;
    }
    AUREA_CHECK_EQ(expected.width, actual.width);
    AUREA_CHECK_EQ(expected.height, actual.height);
    if (expected.width != actual.width || expected.height != actual.height) return;
    u32 maxDiff = 0;
    f64 sum = 0;
    for (usize i = 0; i < actual.rgba.size(); ++i) {
        const u32 d = static_cast<u32>(std::abs(static_cast<int>(actual.rgba[i]) - static_cast<int>(expected.rgba[i])));
        maxDiff = std::max(maxDiff, d);
        sum += d;
    }
    const f64 mean = sum / static_cast<f64>(actual.rgba.size());
    if (maxDiff > 3 || mean > 0.35) {
        (void)write_png(std::string(name) + "_obtido.png", actual);
        std::printf("\n    golden '%s': diferenca maxima %u, media %.3f (salvo %s_obtido.png)\n",
                    name, maxDiff, mean, name);
    }
    AUREA_CHECK(maxDiff <= 3);
    AUREA_CHECK(mean <= 0.35);
}

} // namespace

// =============================================================================
// Backend
// =============================================================================
AUREA_TEST(Gpu, ChannelSplitSeparatesChannelsAndPreservesIdentity) {
    if(!gpu().ok)return;
    Scene s(96,64);
    const auto id=s.solid(8,8,{1,1,1,1},48,32);
    const auto baseline=s.render();
    auto& fx=s.add_effect(id,effect_keys::kRgbSplit);
    fx.params[0].constant.v[0]=16;
    fx.params[4].constant.v[0]=-16;
    const auto split=s.render();
    AUREA_CHECK(split.v(64,32).x>.9f && split.v(64,32).y<.01f && split.v(64,32).z<.01f);
    AUREA_CHECK(split.v(48,32).y>.9f && split.v(48,32).x<.01f && split.v(48,32).z<.01f);
    AUREA_CHECK(split.v(32,32).z>.9f && split.v(32,32).x<.01f && split.v(32,32).y<.01f);
    fx.params[6].constant.v[0]=0;
    const auto unmixed=s.render();
    AUREA_CHECK(unmixed.px==baseline.px);
    fx.params[6].constant.v[0]=100;
    fx.params[0].constant.v[0]=0;fx.params[4].constant.v[0]=0;
    AUREA_CHECK(s.render().px==baseline.px);
}

AUREA_TEST(Gpu, ChannelSplitRadialCenterAndSignedAmount) {
    if(!gpu().ok)return;
    Scene s(96,64);
    auto source=uniform_image(96,64,0,0,0,0);
    for(u32 y=28;y<36;++y)for(u32 x=60;x<66;++x){
        auto* pixel=&source.rgba[(y*96+x)*4];pixel[0]=pixel[1]=pixel[2]=pixel[3]=255;
    }
    const auto id=s.image(std::move(source),48,32);
    const auto baseline=s.render();
    auto& fx=s.add_effect(id,effect_keys::kChromaticAberration);
    fx.params[0].constant.v[0]=8;
    const auto positive=s.render();
    fx.params[0].constant.v[0]=-8;
    const auto negative=s.render();
    f64 red=0,blue=0,rm=0,bm=0;
    for(u32 y=0;y<64;++y)for(u32 x=0;x<96;++x){
        const auto p=positive.v(x,y),n=negative.v(x,y);
        red+=p.x*x;rm+=p.x;blue+=p.z*x;bm+=p.z;
        AUREA_CHECK(std::abs(p.x-n.z)<.001f && std::abs(p.z-n.x)<.001f);
    }
    AUREA_CHECK(rm>1 && bm>1 && red/rm>blue/bm+3);
    fx.params[0].constant.v[0]=0;
    AUREA_CHECK(s.render().px==baseline.px);
}

AUREA_TEST(Gpu, Vulkan10CompatibilityRendersPixels) {
    Gpu legacy(true);
    AUREA_CHECK(legacy.ok);
    if (!legacy.ok) return;
    AUREA_CHECK(!legacy.backend.capabilities().zero_copy_video());
    auto project = Project::create_new(32, 32, 30, "compatibility");
    AUREA_CHECK(project.ok());
    if (!project.ok()) return;
    auto* comp = project->timeline().composition(project->timeline().root());
    comp->set_background(Color{1, 0, 0, 1});
    RenderSettings rs;
    rs.dither = false;
    FrameSnapshot snap;
    legacy.renderer.prepare(*comp, *project, FrameIndex{0}, nullptr, nullptr, nullptr,
                            rs, 1, 0, DecodeMode::Still, 1, snap);
    OffscreenTarget target{legacy.target(32, 32), 32, 32};
    FrameStats stats;
    RenderTimings timings;
    AUREA_CHECK(legacy.renderer.render(snap, rs, &target, stats, timings).ok());
    legacy.backend.wait_idle();
    std::vector<u16> pixels(32 * 32 * 4);
    AUREA_CHECK(legacy.backend.read_texture(target.texture, pixels.data(), 32 * 8).ok());
    AUREA_CHECK(std::abs(half_to_float(pixels[0]) - 1.0f) < 0.005f);
    AUREA_CHECK(std::abs(half_to_float(pixels[1])) < 0.005f);
    AUREA_CHECK(std::abs(half_to_float(pixels[3]) - 1.0f) < 0.005f);
}

AUREA_TEST(Gpu, BackendReportsRealCapabilities) {
    AUREA_REQUIRE_GPU();
    const GPUCapabilities& c = gpu().backend.capabilities();
#if defined(AUREA_TEST_GLES)
    AUREA_CHECK(c.apiMajor >= 3 && (c.apiMajor > 3 || c.apiMinor >= 1));
#else
    AUREA_CHECK(c.apiMajor == 1 && c.apiMinor >= 1);
#endif
    AUREA_CHECK(!c.deviceName.empty());
    AUREA_CHECK(c.maxTexture2D >= 4096);
    AUREA_CHECK(c.rgba16fRenderable && c.rgba16fFilterable);
#if !defined(AUREA_TEST_GLES)
    // Vulkan exposes heap sizes; core OpenGL ES does not.
    AUREA_CHECK(!c.heaps.empty());
#endif
    AUREA_CHECK(gpu().renderer.pipelines_prewarmed() >= 15);
    std::printf("(%s) ", c.summary().c_str());
}

AUREA_TEST(Gpu, SolidLayerLandsWhereTheTransformSays) {
    AUREA_REQUIRE_GPU();
    Scene s(256, 144);
    s.solid(64, 32, Vec4{1, 0.5f, 0, 1}, 128, 72);
    const FloatImage img = s.render();
    AUREA_CHECK(near4(img.v(128, 72), Vec4{1, srgb_decode(0.5f), 0, 1}, 0.004f));
    AUREA_CHECK(near4(img.v(100, 60), Vec4{1, srgb_decode(0.5f), 0, 1}, 0.004f));
    AUREA_CHECK(near4(img.v(90, 72), Vec4{0, 0, 0, 1}, 0.001f));    // fora, à esquerda
    AUREA_CHECK(near4(img.v(128, 50), Vec4{0, 0, 0, 1}, 0.001f));   // fora, acima
}

AUREA_TEST(Gpu, ImageKeepsOrientationAndColor) {
    AUREA_REQUIRE_GPU();
    Scene s(128, 72);
    s.image(quadrants(128, 72), 64, 36);
    const FloatImage img = s.render();
    AUREA_CHECK(near4(img.v(20, 15), Vec4{1, 0, 0, 1}, 0.004f));
    AUREA_CHECK(near4(img.v(100, 15), Vec4{0, 1, 0, 1}, 0.004f));
    AUREA_CHECK(near4(img.v(20, 60), Vec4{0, 0, 1, 1}, 0.004f));
    AUREA_CHECK(near4(img.v(100, 60), Vec4{1, 1, 1, 1}, 0.004f));
}

AUREA_TEST(Gpu, RotationTransformMovesTheQuadrants) {
    AUREA_REQUIRE_GPU();
    Scene s(144, 144);
    const LayerId id = s.image(quadrants(128, 128), 72, 72);
    s.comp->layer(id)->transform.rotation = Vec3{0, 0, 90};
    const FloatImage img = s.render();
    // 90° horário (y para baixo): o vermelho (sup. esq.) vai para sup. dir.
    AUREA_CHECK(near4(img.v(110, 30), Vec4{1, 0, 0, 1}, 0.01f));
    AUREA_CHECK(near4(img.v(30, 30), Vec4{0, 0, 1, 1}, 0.01f));
}

AUREA_TEST(Gpu, TwoLayersCompositeInCoreOrderWithOpacity) {
    AUREA_REQUIRE_GPU();
    Scene s(128, 72);
    s.solid(128, 72, Vec4{1, 0, 0, 1}, 64, 36);                    // fundo
    const LayerId front = s.solid(64, 36, Vec4{1, 1, 1, 1}, 64, 36);   // frente
    s.comp->layer(front)->transform.opacity = 0.5f;
    FloatImage img = s.render();
    AUREA_CHECK(near4(img.v(64, 36), Vec4{1, 0.5f, 0.5f, 1}, 0.003f));
    AUREA_CHECK(near4(img.v(5, 5), Vec4{1, 0, 0, 1}, 0.002f));
    // Trocar a ordem no Core troca a composição: o vermelho opaco cobre tudo.
    AUREA_CHECK(s.comp->reorder_layer(front, 0));
    img = s.render();
    AUREA_CHECK(near4(img.v(64, 36), Vec4{1, 0, 0, 1}, 0.002f));
}

AUREA_TEST(Gpu, PreviewScaleKeepsLogicalCoordinates) {
    AUREA_REQUIRE_GPU();
    Scene s(256, 144);
    s.image(quadrants(128, 72), 128, 72);
    const FloatImage full = s.render(FrameIndex{0}, 1);
    const FloatImage half = s.render(FrameIndex{0}, 2);
    const FloatImage quarter = s.render(FrameIndex{0}, 4);
    AUREA_CHECK_EQ(half.width, static_cast<u32>(128));
    AUREA_CHECK_EQ(quarter.width, static_cast<u32>(64));
    AUREA_CHECK(near4(full.mean(), half.mean(), 0.01f));
    AUREA_CHECK(near4(full.mean(), quarter.mean(), 0.02f));
    // O mesmo ponto lógico tem a mesma cor em qualquer escala.
    AUREA_CHECK(near4(full.v(100, 55), half.v(50, 27), 0.01f));
}

AUREA_TEST(PrecompInstancesGpu, DuplicatedVideoPrecompsKeepIndependentSourceFrames) {
    AUREA_REQUIRE_GPU();
    Scene s(128, 64);
    SyntheticConfig cfg; cfg.width = cfg.height = 64; cfg.pattern = SyntheticPattern::FrameGray;
    const LayerId video = s.video(cfg, 32, 32);
    auto& timeline = s.project.timeline();
    const CompositionId childId = timeline.create_composition("shared video", 64, 64, 30.);
    s.comp = timeline.composition(timeline.root());
    auto* child = timeline.composition(childId);
    child->set_transparent_background(true);
    const LayerId inner = child->add_layer(LayerKind::Video, "frame gray");
    *child->layer(inner) = *s.comp->layer(video);
    s.comp->remove_layer(video);
    for (int i = 0; i < 2; ++i) {
        const auto id = s.comp->add_layer(LayerKind::Composition, "instance");
        auto* layer = s.comp->layer(id);
        layer->nested.composition = childId;
        layer->offset = FrameIndex{i * 15};
        layer->transform.anchor = Vec3{32, 32, 0};
        layer->transform.position = Vec3{32.f + i * 64.f, 32, 0};
    }
    const auto expected = [](u32 frame) {
        const f32 code = std::clamp((frame_gray_code(frame) - 16.f) / 219.f, 0.f, 1.f);
        return srgb_decode(code);
    };
    for (const i64 frame : {0, 7, 0, 15, 3}) for (const u32 denominator : {1u, 2u}) {
        const auto image = s.render(FrameIndex{frame}, denominator, true);
        const f32 left = image.v(32 / denominator, 32 / denominator).x;
        const f32 right = image.v(96 / denominator, 32 / denominator).x;
        std::printf("    independent precomp frame %lld/%lld den%u: %.4f / %.4f\n", frame, frame + 15, denominator, left, right);
        AUREA_CHECK_NEAR(left, expected(static_cast<u32>(frame)), .006f);
        AUREA_CHECK_NEAR(right, expected(static_cast<u32>(frame + 15)), .006f);
        AUREA_CHECK(std::fabs(left - right) > .05f);
    }
}

AUREA_TEST(Gpu, VideoPreviewScaleKeepsGeometryAndReusesPlaneUpload) {
    AUREA_REQUIRE_GPU();
    Scene s(256, 144);
    SyntheticConfig cfg;
    cfg.width = 128; cfg.height = 64;
    s.video(cfg, 128, 72);
    const FloatImage full = s.render();
    const u64 uploaded = gpu().renderer.video_plane_upload_bytes();
    for (u32 den : {2u, 4u, 8u, 1u}) {
        const FloatImage img = s.render(FrameIndex{0}, den);
        AUREA_CHECK_EQ(img.width, 256u / den);
        // Well inside/outside the same logical layer bounds (64,40)-(192,104).
        AUREA_CHECK(near4(img.v(80 / den, 56 / den), full.v(80, 56), 0.025f));
        AUREA_CHECK(near4(img.v(176 / den, 88 / den), full.v(176, 88), 0.025f));
        AUREA_CHECK(near4(img.v(24 / den, 56 / den), full.v(24, 56), 0.025f));
        AUREA_CHECK_EQ(gpu().renderer.video_plane_upload_bytes(), uploaded);
    }
    const FloatImage exported = s.render(FrameIndex{0}, 1, true);
    AUREA_CHECK(near4(exported.mean(), full.mean(), 0.002f));
    AUREA_CHECK_EQ(gpu().renderer.video_plane_upload_bytes(), uploaded);
    (void)s.render(FrameIndex{1});
    AUREA_CHECK(gpu().renderer.video_plane_upload_bytes() > uploaded);
    const u64 next = gpu().renderer.video_plane_upload_bytes();
    s.media.close_all(); // Same PTS/dimensions, but a different decoded allocation.
    (void)s.render(FrameIndex{1});
    AUREA_CHECK(gpu().renderer.video_plane_upload_bytes() > next);
}

// =============================================================================
// Vídeo: NV12 → espaço de trabalho, com metadados de cor
// =============================================================================
AUREA_TEST(Gpu, Nv12Bt709LimitedDecodesToExactColors) {
    AUREA_REQUIRE_GPU();
    Scene s(64, 36);
    SyntheticConfig cfg;
    cfg.color.matrix = YCbCrMatrix::BT709;
    cfg.color.fullRange = false;
    s.video(cfg, 32, 18);
    const FloatImage img = s.render();
    AUREA_CHECK(near4(img.v(8, 6), Vec4{1, 0, 0, 1}, 0.02f));
    AUREA_CHECK(near4(img.v(56, 6), Vec4{0, 1, 0, 1}, 0.02f));
    AUREA_CHECK(near4(img.v(8, 30), Vec4{0, 0, 1, 1}, 0.02f));
    AUREA_CHECK(near4(img.v(56, 30), Vec4{1, 1, 1, 1}, 0.02f));
}

AUREA_TEST(Gpu, Nv12Bt601FullRangeUsesItsOwnMetadata) {
    // Nada de assumir BT.709 limitado: o mesmo vermelho codificado em BT.601
    // faixa completa tem de sair vermelho também.
    AUREA_REQUIRE_GPU();
    Scene s(64, 36);
    SyntheticConfig cfg;
    cfg.color.matrix = YCbCrMatrix::BT601;
    cfg.color.primaries = ColorPrimaries::BT601;
    cfg.color.fullRange = true;
    s.video(cfg, 32, 18);
    const FloatImage img = s.render();
    AUREA_CHECK(near4(img.v(8, 6), Vec4{1, 0, 0, 1}, 0.02f));
    AUREA_CHECK(near4(img.v(56, 6), Vec4{0, 1, 0, 1}, 0.02f));
    AUREA_CHECK(near4(img.v(8, 30), Vec4{0, 0, 1, 1}, 0.02f));
}

AUREA_TEST(Gpu, SdrVideoRoundTripsItsCodes) {
    // Um vídeo sem efeito tem de sair com os MESMOS códigos que entrou.
    AUREA_REQUIRE_GPU();
    Scene s(64, 36);
    SyntheticConfig cfg;
    cfg.pattern = SyntheticPattern::FrameGray;
    s.video(cfg, 32, 18);
    for (u32 frame : {0u, 17u, 123u}) {
        const FloatImage img = s.render(FrameIndex{frame});
        const f32 code = (static_cast<f32>(frame_gray_code(frame)) - 16.0f) / 219.0f;
        const f32 encoded = srgb_encode(img.v(32, 18).x);
        AUREA_CHECK_NEAR(encoded, code, 0.002);
    }
}

AUREA_TEST(Gpu, AnimatedSpeedShowsTheIntegratedSourceFrame) {
    // O render (o mesmo do preview e do export) decodifica o quadro da fonte
    // da INTEGRAL da velocidade: 1× → 3× em 20 quadros = fonte u + u²/20.
    AUREA_REQUIRE_GPU();
    Scene s(64, 36);
    SyntheticConfig cfg;
    cfg.pattern = SyntheticPattern::FrameGray;
    const LayerId id = s.video(cfg, 32, 18);
    Track& t = s.comp->layer(id)->tracks.get_or_create(TrackProperty::Speed);
    t.set(FrameIndex{0}, 1.0f);
    t.set(FrameIndex{20}, 3.0f);
    for (auto [frame, source] : {std::pair<u32, u32>{10, 15}, {20, 40}, {30, 70}}) {
        const FloatImage img = s.render(FrameIndex{frame});
        const f32 code = (static_cast<f32>(frame_gray_code(source)) - 16.0f) / 219.0f;
        AUREA_CHECK_NEAR(srgb_encode(img.v(20, 20).y), code, 0.002);
    }
}

AUREA_TEST(Gpu, VideoShowsTheFrameOfTheRequestedTime) {
    AUREA_REQUIRE_GPU();
    Scene s(64, 36);
    SyntheticConfig cfg;
    cfg.pattern = SyntheticPattern::FrameGray;
    const LayerId id = s.video(cfg, 32, 18);
    s.comp->layer(id)->offset = FrameIndex{10};   // conteúdo deslocado na layer
    const FloatImage img = s.render(FrameIndex{40});
    const f32 code = (static_cast<f32>(frame_gray_code(50)) - 16.0f) / 219.0f;
    AUREA_CHECK_NEAR(srgb_encode(img.v(20, 20).y), code, 0.002);
}

// =============================================================================
// Passe de SAÍDA — o caminho do aparelho. Os testes offscreen param na
// composição (RGBA16F) e nunca passam pelo passe "saida" que leva a imagem ao
// swapchain: letterbox, zoom, pan, pré-rotação e a média de área quando a
// composição encolhe no display. É só ali que o preview do celular vive, com
// os ajustes que o host nunca vê: preview em 1/2, calor (heavyScale < 1),
// backbuffer em paisagem pré-girado 90° e zoom < 1. Um vídeo tem de chegar ao
// display com as quatro cores do padrão — nunca preto.
// =============================================================================
namespace {

struct DisplayImage {
    u32 width = 0, height = 0;
    std::vector<u8> rgba;   // UNORM codificado, como o swapchain
    [[nodiscard]] const u8* at(u32 x, u32 y) const { return &rgba[(static_cast<usize>(y) * width + x) * 4]; }
};

/// Pixels a ≤ `tol` (por canal) de (r,g,b) e o centro de massa deles.
u32 count_color(const DisplayImage& img, int r, int g, int b, int tol, f32& cx, f32& cy) {
    u32 n = 0;
    f64 sx = 0, sy = 0;
    for (u32 y = 0; y < img.height; ++y) {
        for (u32 x = 0; x < img.width; ++x) {
            const u8* p = img.at(x, y);
            if (std::abs(static_cast<int>(p[0]) - r) <= tol && std::abs(static_cast<int>(p[1]) - g) <= tol
                && std::abs(static_cast<int>(p[2]) - b) <= tol) {
                ++n;
                sx += x;
                sy += y;
            }
        }
    }
    cx = n ? static_cast<f32>(sx / n) : -1.0f;
    cy = n ? static_cast<f32>(sy / n) : -1.0f;
    return n;
}

/// Renderiza o instante 0 pelo passe de saída num "backbuffer" RGBA8 de
/// `dispW`×`dispH` pixels FÍSICOS com a pré-rotação `rot` e os ajustes `rsIn`,
/// e lê o display de volta.
DisplayImage render_display(Scene& s, u32 dispW, u32 dispH, SurfaceRotation rot, const RenderSettings& rsIn) {
    Gpu& g = gpu();
    RenderSettings rs = rsIn;
    FrameSnapshot snap;
    static u64 frame = 500000;
    for (int attempt = 0; attempt < 1500; ++attempt) {
        g.renderer.prepare(*s.comp, s.project, FrameIndex{0}, &s.media, &Scene::lookup, &s, rs, ++frame, 0,
                           DecodeMode::Still, 1.0f, snap);
        if (snap.missingVideoFrames == 0 && snap.staleVideoFrames == 0) break;
        for (RenderLayer& l : snap.layers) l.source.frame.reset();
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    const u32 den = std::max(1u, rs.previewDenominator);
    const u32 w = std::max(1u, s.comp->width() / den);
    const u32 h = std::max(1u, s.comp->height() / den);
    OffscreenTarget off{g.target(w, h), w, h};
    TextureDesc dd;
    dd.width = dispW;
    dd.height = dispH;
    dd.format = SurfaceFormat::RGBA8;
    dd.renderTarget = true;
    dd.sampled = true;
    dd.transferSrc = true;
    dd.debugName = "display-de-teste";
    auto display = g.backend.create_texture(dd);
    AUREA_CHECK(display.ok());
    DisplayImage img;
    if (!display.ok()) return img;
    off.display = *display;
    off.displayWidth = dispW;
    off.displayHeight = dispH;
    off.displayRotation = rot;
    FrameStats stats;
    RenderTimings timings;
    const Status st = g.renderer.render(snap, rs, &off, stats, timings);
    AUREA_CHECK_MSG(st.ok(), "render pelo passe de saida falhou");
    g.backend.wait_idle();
    img.width = dispW;
    img.height = dispH;
    img.rgba.resize(static_cast<usize>(dispW) * dispH * 4);
    AUREA_CHECK(g.backend.read_texture(*display, img.rgba.data(), dispW * 4).ok());
    g.backend.destroy_texture(*display);
    return img;
}

} // namespace

AUREA_TEST(Gpu, VideoReachesTheDisplayThroughTheOutputPassWithPhoneSettings) {
    AUREA_REQUIRE_GPU();
    // Composição em pé (256×448) coberta pelo vídeo: quadrantes vermelho (cima
    // à esquerda), verde (cima à direita), azul (baixo à esquerda) e branco.
    Scene s(256, 448);
    SyntheticConfig cfg;
    cfg.width = 256;
    cfg.height = 448;
    s.video(cfg, 128, 224);

    // 1) Sem rotação, preview cheio, zoom 1: a referência da orientação.
    {
        RenderSettings rs;
        rs.dither = true;
        const DisplayImage img = render_display(s, 256, 448, SurfaceRotation::None, rs);
        if (img.rgba.empty()) return;
        f32 cx[4], cy[4], px, py;
        const u32 red = count_color(img, 255, 0, 0, 24, cx[0], cy[0]);
        const u32 green = count_color(img, 0, 255, 0, 24, cx[1], cy[1]);
        const u32 blue = count_color(img, 0, 0, 255, 24, cx[2], cy[2]);
        const u32 white = count_color(img, 255, 255, 255, 24, cx[3], cy[3]);
        const u32 black = count_color(img, 0, 0, 0, 8, px, py);
        std::printf("\n    display 256x448 reto: vermelho %u verde %u azul %u branco %u preto %u", red, green, blue,
                    white, black);
        // Cada quadrante: 128×224 = 28672 px (a borda entre eles mistura).
        for (u32 n : {red, green, blue, white}) {
            AUREA_CHECK(n > 28672u * 9 / 10);
            AUREA_CHECK(n <= 28672u);
        }
        AUREA_CHECK_EQ(black, 0u);
        AUREA_CHECK(cx[0] < 128.0f && cy[0] < 224.0f);   // vermelho em cima à esquerda
        AUREA_CHECK(cx[1] > 128.0f && cy[1] < 224.0f);   // verde em cima à direita
        AUREA_CHECK(cx[2] < 128.0f && cy[2] > 224.0f);   // azul embaixo à esquerda
    }

    // 2) O celular: preview em 1/2, calor, dither, backbuffer em PAISAGEM
    //    (448×256 físicos) que o sistema pede pré-girado 90° — o display
    //    lógico é 256×448, em pé — e zoom 0,5.
    {
        RenderSettings rs;
        rs.previewDenominator = 2;
        rs.heavyScale = 0.5f;
        rs.viewportZoom = 0.5f;
        rs.dither = true;
        const DisplayImage img = render_display(s, 448, 256, SurfaceRotation::Rotate90, rs);
        if (img.rgba.empty()) return;
        f32 cx[4], cy[4], px, py;
        const u32 red = count_color(img, 255, 0, 0, 24, cx[0], cy[0]);
        const u32 green = count_color(img, 0, 255, 0, 24, cx[1], cy[1]);
        const u32 blue = count_color(img, 0, 0, 255, 24, cx[2], cy[2]);
        const u32 white = count_color(img, 255, 255, 255, 24, cx[3], cy[3]);
        const u32 black = count_color(img, 0, 0, 0, 8, px, py);
        std::printf("\n    display 448x256 girado 90, preview 1/2, zoom 0,5: vermelho %u verde %u azul %u branco %u preto %u",
                    red, green, blue, white, black);
        // Com zoom 0,5 a composição ocupa 128×224 lógicos: cada quadrante 64×112 = 7168 px.
        for (u32 n : {red, green, blue, white}) {
            AUREA_CHECK(n > 7168u * 8 / 10);
            AUREA_CHECK(n < 7168u * 12 / 10);
        }
        AUREA_CHECK_EQ(black, 0u);   // nem o vídeo nem a área de trabalho saem pretos
        // Pré-rotação: o eixo X lógico vira o eixo Y físico. Vermelho e verde
        // (lado a lado na composição) ficam um sobre o outro no backbuffer;
        // vermelho e azul (um sobre o outro) ficam lado a lado.
        AUREA_CHECK(std::fabs(cx[0] - cx[1]) < 4.0f);
        AUREA_CHECK(std::fabs(cy[0] - cy[1]) > 50.0f);
        AUREA_CHECK(std::fabs(cy[0] - cy[2]) < 4.0f);
        AUREA_CHECK(std::fabs(cx[0] - cx[2]) > 100.0f);
    }

    // 3) Encolhida no display (zoom 0,25 com preview em 1/2): 2 texels da
    //    composição por pixel — a média de área de 4 amostras do shader de
    //    saída (params.y ≥ 1,33). Continua com as quatro cores, nada preto.
    {
        RenderSettings rs;
        rs.previewDenominator = 2;
        rs.heavyScale = 0.5f;
        rs.viewportZoom = 0.25f;
        rs.dither = true;
        const DisplayImage img = render_display(s, 448, 256, SurfaceRotation::Rotate90, rs);
        if (img.rgba.empty()) return;
        f32 cx, cy, px, py;
        const u32 red = count_color(img, 255, 0, 0, 24, cx, cy);
        const u32 green = count_color(img, 0, 255, 0, 24, cx, cy);
        const u32 blue = count_color(img, 0, 0, 255, 24, cx, cy);
        const u32 white = count_color(img, 255, 255, 255, 24, cx, cy);
        const u32 black = count_color(img, 0, 0, 0, 8, px, py);
        std::printf("\n    display 448x256 girado 90, preview 1/2, zoom 0,25 (4 amostras): vermelho %u verde %u azul %u branco %u preto %u",
                    red, green, blue, white, black);
        // Cada quadrante 32×56 = 1792 px; a média de área mistura uma faixa
        // de ~2 px nas bordas entre eles.
        for (u32 n : {red, green, blue, white}) {
            AUREA_CHECK(n > 1792u * 7 / 10);
            AUREA_CHECK(n < 1792u * 12 / 10);
        }
        AUREA_CHECK_EQ(black, 0u);
    }
}

// =============================================================================
// Efeitos — verificação analítica
// =============================================================================
AUREA_TEST(Gpu, ExposureDoublesTheLightPerStop) {
    AUREA_REQUIRE_GPU();
    Scene s(64, 64);
    const LayerId id = s.image(uniform_image(64, 64, 128, 64, 32), 32, 32);
    s.add_effect(id, effect_keys::kExposure).params[0].constant.v[0] = 1.0f;
    const FloatImage img = s.render();
    const Vec4 in{srgb_decode(128 / 255.0f), srgb_decode(64 / 255.0f), srgb_decode(32 / 255.0f), 1};
    AUREA_CHECK(near4(img.v(32, 32), Vec4{in.x * 2, in.y * 2, in.z * 2, 1}, 0.003f));
}

AUREA_TEST(Gpu, SaturationMinus100IsLuminance) {
    AUREA_REQUIRE_GPU();
    Scene s(32, 32);
    const LayerId id = s.image(uniform_image(32, 32, 200, 40, 90), 16, 16);
    s.add_effect(id, effect_keys::kSaturation).params[0].constant.v[0] = -100.0f;
    const FloatImage img = s.render();
    const f32 r = srgb_decode(200 / 255.0f), g = srgb_decode(40 / 255.0f), b = srgb_decode(90 / 255.0f);
    const f32 l = 0.2126f * r + 0.7152f * g + 0.0722f * b;
    AUREA_CHECK(near4(img.v(16, 16), Vec4{l, l, l, 1}, 0.003f));
}

AUREA_TEST(Gpu, FusedColorStackMatchesTheSequence) {
    // Exposição + saturação + matriz no MESMO passe = aplicar uma depois da
    // outra. A fusão não pode mudar o resultado.
    AUREA_REQUIRE_GPU();
    Scene s(32, 32);
    const LayerId id = s.image(uniform_image(32, 32, 180, 120, 60), 16, 16);
    s.add_effect(id, effect_keys::kExposure).params[0].constant.v[0] = 0.5f;
    s.add_effect(id, effect_keys::kSaturation).params[0].constant.v[0] = 50.0f;
    EffectInstance& m = s.add_effect(id, effect_keys::kColorMatrix);
    // Troca R e B.
    for (u32 i = 0; i < 12; ++i) m.params[i].constant.v[0] = 0.0f;
    m.params[2].constant.v[0] = 1.0f;   // R ← B
    m.params[5].constant.v[0] = 1.0f;   // G ← G
    m.params[8].constant.v[0] = 1.0f;   // B ← R
    const FloatImage img = s.render();
    f32 c[3] = {srgb_decode(180 / 255.0f), srgb_decode(120 / 255.0f), srgb_decode(60 / 255.0f)};
    for (f32& v : c) v *= std::pow(2.0f, 0.5f);
    const f32 l = 0.2126f * c[0] + 0.7152f * c[1] + 0.0722f * c[2];
    // Luz negativa não existe: cada operação limita em 0 (o shader faz isso
    // por etapa, e a saturação alta empurra o azul abaixo de zero aqui).
    for (f32& v : c) v = std::fmax(0.0f, l + (v - l) * 1.5f);
    AUREA_CHECK(near4(img.v(16, 16), Vec4{c[2], c[1], c[0], 1}, 0.004f));
    AUREA_CHECK_EQ(gpu().renderer.graph_stats().passesExecuted, static_cast<u32>(3));   // imagem, cor, composição
}

AUREA_TEST(Gpu, LevelsAndBrightnessWorkOnEncodedValues) {
    AUREA_REQUIRE_GPU();
    Scene s(32, 32);
    const LayerId id = s.image(uniform_image(32, 32, 128, 128, 128), 16, 16);
    EffectInstance& lv = s.add_effect(id, effect_keys::kLevels);
    lv.params[0].constant.v[0] = 64.0f;    // preto de entrada
    lv.params[1].constant.v[0] = 192.0f;   // branco de entrada
    const FloatImage img = s.render();
    // (128-64)/(192-64) = 0.5 codificado.
    AUREA_CHECK_NEAR(srgb_encode(img.v(16, 16).x), 0.5f, 0.004);
}

AUREA_TEST(Gpu, CurvesInvertEncodedValues) {
    AUREA_REQUIRE_GPU();
    Scene s(32, 32);
    const LayerId id = s.image(uniform_image(32, 32, 51, 51, 51), 16, 16);
    EffectInstance& cv = s.add_effect(id, effect_keys::kCurves);
    cv.curves[0].channel[0] = {{0.0f, 1.0f}, {1.0f, 0.0f}};
    const FloatImage img = s.render();
    AUREA_CHECK_NEAR(srgb_encode(img.v(16, 16).y), 1.0f - 51.0f / 255.0f, 0.006);
}

AUREA_TEST(Gpu, TintMapsLuminanceBetweenTwoColors) {
    AUREA_REQUIRE_GPU();
    Scene s(32, 32);
    const LayerId id = s.image(uniform_image(32, 32, 255, 255, 255), 16, 16);
    EffectInstance& t = s.add_effect(id, effect_keys::kTint);
    t.params[1].constant = ParamValue::color(0.2f, 0.4f, 0.8f, 1.0f);   // branco → azulado
    const FloatImage img = s.render();
    AUREA_CHECK(near4(img.v(16, 16), Vec4{0.2f, 0.4f, 0.8f, 1}, 0.004f));
}

AUREA_TEST(Gpu, GaussianBlurConservesEnergyAndIsSymmetric) {
    AUREA_REQUIRE_GPU();
    for (f32 radius : {6.0f, 60.0f}) {   // 60 passa pela pirâmide de redução
        Scene s(256, 256);
        ImagePixels px = uniform_image(128, 128, 0, 0, 0);
        for (u32 y = 48; y < 80; ++y) for (u32 x = 48; x < 80; ++x) {
            u8* p = &px.rgba[(static_cast<usize>(y) * 128 + x) * 4];
            p[0] = p[1] = p[2] = 255;
        }
        const LayerId id = s.image(px, 128, 128);
        const FloatImage before = s.render();
        s.add_effect(id, effect_keys::kGaussianBlur).params[0].constant.v[0] = radius;
        const FloatImage after = s.render();
        AUREA_CHECK_NEAR(after.mean().x, before.mean().x, before.mean().x * 0.02);
        // Simetria em torno do centro do quadrado (x = 128).
        for (u32 d : {5u, 12u, 20u}) {
            AUREA_CHECK_NEAR(after.v(128 - d, 128).x, after.v(128 + d - 1, 128).x, 0.01);
        }
        if (radius > 16.0f) AUREA_CHECK(after.v(128, 128).x < 1.0f);   // raio maior que o quadrado: o centro espalhou
        AUREA_CHECK(after.v(128 + 16 + 3, 128).x > 0.01f);  // e vazou para fora
        for (f32 v : after.px) AUREA_CHECK(std::isfinite(v));
    }
}

AUREA_TEST(Gpu, GlowAddsLightOnlyAboveThreshold) {
    AUREA_REQUIRE_GPU();
    Scene s(128, 128);
    ImagePixels px = uniform_image(128, 128, 0, 0, 0);
    for (u32 y = 56; y < 72; ++y) for (u32 x = 56; x < 72; ++x) {
        u8* p = &px.rgba[(static_cast<usize>(y) * 128 + x) * 4];
        p[0] = p[1] = p[2] = 255;
    }
    const LayerId bright = s.image(px, 64, 64);
    // O desenho anterior do Brilho (algoritmo 0, slot 4), com o limiar que ele
    // gravava (60 %): é o que um projeto antigo abre. O algoritmo novo tem os
    // testes de LightGlowGoldenGpu.inl.
    auto legacy = [](EffectInstance& g) {
        g.params[0].constant = ParamValue::scalar(60.0f);
        g.params[4].constant = ParamValue::scalar(0.0f);
    };
    legacy(s.add_effect(bright, effect_keys::kGlow));
    const FloatImage img = s.render();
    AUREA_CHECK(img.v(64 + 8 + 4, 64).x > 0.02f);    // halo fora do quadrado
    AUREA_CHECK(img.v(64, 64).x >= 1.0f - 1e-3f);    // o brilho só soma

    Scene d(64, 64);
    const LayerId dark = d.image(uniform_image(64, 64, 60, 60, 60), 32, 32);
    legacy(d.add_effect(dark, effect_keys::kGlow));
    const FloatImage dimg = d.render();
    AUREA_CHECK_NEAR(dimg.v(32, 32).x, srgb_decode(60 / 255.0f), 0.002);
}

/// A instância nova nasce no modo de referência (61e972f56, 1.1.1), que não lê os controles
/// clássicos. Os projetos salvos usam o modo clássico: é ele que estes testes medem.
void classic_deep_glow(EffectInstance& e) {
    const u32 mode = gpu().effects.params(e.type)->find("render_mode");
    AUREA_CHECK(mode < e.params.size());
    if (mode < e.params.size()) e.params[mode].constant = ParamValue::scalar(0);
}

AUREA_TEST(Gpu, DeepGlowOpticalHaloSurvivesTransparencyAndExposure) {
    AUREA_REQUIRE_GPU();
    Scene s(256, 256);
    s.comp->set_background(Color{0, 0, 0, 0});
    const LayerId id = s.image(uniform_image(16, 16, 255, 255, 255), 128, 128);
    auto& e = s.add_effect(id, effect_keys::kDeepGlow);
    classic_deep_glow(e);
    e.params[15].constant = ParamValue::scalar(0); // algoritmo 0: os dois halos (projeto antigo)
    e.params[0].constant = ParamValue::scalar(0); // no threshold attenuation
    e.params[2].constant = ParamValue::scalar(80);
    e.params[3].constant = ParamValue::scalar(0); // isolate optical halo
    e.params[4].constant = ParamValue::scalar(1);
    e.params[10].constant = ParamValue::boolean(true); // glow only
    const FloatImage base = s.render();
    const Vec4 near = base.v(140, 128), far = base.v(154, 128);
    AUREA_CHECK(near.x > .001f && near.w > 0);
    AUREA_CHECK(far.x > .00001f && far.w > 0);
    AUREA_CHECK(near.x > far.x);
    // Symmetry verifies the expanded-region UV mapping (16px source in 176px output).
    AUREA_CHECK_NEAR(base.v(115,128).x, near.x, .003f);
    e.params[13].constant = ParamValue::scalar(1); // one stop doubles emitted light
    const FloatImage exposed = s.render();
    AUREA_CHECK_NEAR(exposed.v(140,128).x, near.x * 2, .003f);
    e.params[4].constant = ParamValue::scalar(0);
    const FloatImage dark = s.render();
    AUREA_CHECK_NEAR(dark.mean().x, 0, .00001f);
    // Scene::render reads the final display target, whose alpha is opaque.
    for (f32 v : base.px) AUREA_CHECK(std::isfinite(v));
}

// Brilho profundo em cor forte: pela luminância um vermelho puro (0,21) não
// passava do limite padrão (55%) e só as cores claras brilhavam.
AUREA_TEST(Gpu, NewDeepGlowUsesLinearOpticalFalloffAndHdrThreshold) {
    AUREA_REQUIRE_GPU();
    Scene scene(256, 256);
    scene.comp->set_background(Color{0, 0, 0, 0});
    const LayerId layer = scene.image(uniform_image(16, 16, 255, 255, 255), 128, 128);
    auto& effect = scene.add_effect(layer, effect_keys::kDeepGlow);
    classic_deep_glow(effect);
    AUREA_CHECK_EQ(effect.params[15].constant.v[0], 2.f);
    effect.params[0].constant = ParamValue::scalar(0.f);
    effect.params[2].constant = ParamValue::scalar(80.f);
    effect.params[10].constant = ParamValue::boolean(true);
    effect.params[16].constant = ParamValue::scalar(1.f);
    effect.params[20].constant = ParamValue::boolean(true);
    const FloatImage first = scene.render();
    const f32 near = first.v(140, 128).x, far = first.v(154, 128).x;
    AUREA_CHECK(near > far && far > .00001f);
    AUREA_CHECK_NEAR(first.v(115, 128).x, near, .003f);
    effect.params[16].constant = ParamValue::scalar(2.f);
    const FloatImage twice = scene.render();
    AUREA_CHECK_NEAR(twice.v(140, 128).x, near * 2.f, .003f);
    effect.params[0].constant = ParamValue::scalar(150.f);
    effect.params[14].constant = ParamValue::scalar(0.f);
    const FloatImage hdrThreshold = scene.render();
    AUREA_CHECK_NEAR(hdrThreshold.mean().x, 0.f, .00001f);
}

AUREA_TEST(Gpu, DeepGlowLightsSaturatedColorsLikeLightOnes) {
    AUREA_REQUIRE_GPU();
    auto glowOf = [](u8 r, u8 g, u8 b) {
        Scene s(128, 128);
        s.comp->set_background(Color{0, 0, 0, 0});
        const LayerId id = s.image(uniform_image(16, 16, r, g, b), 64, 64);
        auto& e = s.add_effect(id, effect_keys::kDeepGlow);   // limite padrão (55%)
        classic_deep_glow(e);
        e.params[10].constant = ParamValue::boolean(true);     // só o brilho
        const FloatImage img = s.render();
        const Vec4 halo = img.v(64 + 14, 64);
        return halo.x + halo.y + halo.z;
    };
    const f32 red = glowOf(255, 0, 0), blue = glowOf(0, 0, 255), white = glowOf(255, 255, 255);
    AUREA_CHECK(red > 0.01f);
    AUREA_CHECK(blue > 0.01f);
    // Mesma intensidade de canal: o vermelho acende como um terço do branco (um canal de três).
    AUREA_CHECK(red > white * 0.2f);
    // Escuro continua sem brilho.
    AUREA_CHECK(glowOf(60, 0, 0) < 0.002f);
}

// Dois quadros que a exportação recusava inteiros (achados pelo Fuzz): recorte do Cartoon Moblur maior
// que a imagem ("empty bounds") e Deep Glow no máximo ("memoria de GPU esgotada").
AUREA_TEST(Gpu, EffectExtremesStillProduceTheFinalFrame) {
    AUREA_REQUIRE_GPU();
    const auto render = [](const char* key, std::initializer_list<std::pair<const char*, f32>> values) {
        Scene s(160, 90);
        s.comp->set_background(Color{0, 0, 0, 1});
        const LayerId id = s.image(uniform_image(64, 36, 255, 255, 255), 80, 45);
        auto& e = s.add_effect(id, key);
        const auto* specs = gpu().effects.params(e.type);
        for (const auto& [name, value] : values) {
            const u32 p = specs->find(name);
            AUREA_CHECK_MSG(p < e.params.size(), name);
            if (p < e.params.size()) e.params[p].constant = ParamValue::scalar(value);
        }
        return s.render(FrameIndex{0}, 1, true);   // confere que o render não falhou
    };
    const FloatImage gone = render("aurea.motion.cartoon_moblur", {{"right", -1000.f}, {"left", -1000.f}});
    AUREA_CHECK_NEAR(gone.mean().x, 0.0f, 1e-4f);
    const FloatImage glow = render(effect_keys::kDeepGlow, {{"ref_radius", 2000.f}, {"ref_aux_expansion", 2000.f},
        {"ref_left", 1000.f}, {"ref_right", 1000.f}, {"ref_top", 1000.f}, {"ref_bottom", 1000.f}});
    AUREA_CHECK(glow.v(80, 45).x > 0.5f);
    for (f32 v : glow.px) AUREA_CHECK(std::isfinite(v));
}

AUREA_TEST(Gpu, PixelSortOrdersRatherThanDuplicatesBrightPixels) {
    AUREA_REQUIRE_GPU();
    Scene s(64, 16);
    auto px=uniform_image(64,16,0,0,0);
    for(u32 y=0;y<16;++y) for(u32 x=0;x<64;++x) {
        const u8 gray=static_cast<u8>(32+((x*17)%64)*3);
        for(u32 c=0;c<3;++c) px.rgba[(y*64+x)*4+c]=gray;
    }
    auto id=s.image(px,32,8);
    auto& e=s.add_effect(id,effect_keys::kPixelSort);
    e.params[0].constant=ParamValue::scalar(0);
    e.params[1].constant=ParamValue::scalar(100);
    e.params[2].constant=ParamValue::scalar(100);
    e.params[3].constant=ParamValue::scalar(0);
    const auto sorted=s.render();
    for(u32 x=0;x<64;++x) AUREA_CHECK_NEAR(sorted.v(x,8).x,srgb_decode((32+x*3)/255.f),.003f);
    e.params[5].constant=ParamValue::boolean(true);
    const auto reversed=s.render();
    for(u32 x=0;x<64;++x) AUREA_CHECK_NEAR(reversed.v(x,8).x,sorted.v(63-x,8).x,.003f);
}

// -----------------------------------------------------------------------------
// Ordenar pixels 0.3.0 (pixel_sort.comp): permutação exata em toda direção,
// comprimento medido na CAMADA (prévia = export), pixels parados intactos.
// -----------------------------------------------------------------------------
namespace {
ImagePixels sort_noise_image(u32 w, u32 h) {
    ImagePixels px = uniform_image(w, h, 0, 0, 0);
    for (u32 y = 0; y < h; ++y) for (u32 x = 0; x < w; ++x) {
        u32 v = (x * 73856093u) ^ (y * 19349663u);
        v ^= v >> 13; v *= 0x5bd1e995u; v ^= v >> 15;
        u8* p = &px.rgba[(static_cast<usize>(y) * w + x) * 4];
        p[0] = static_cast<u8>(v); p[1] = static_cast<u8>(v >> 8); p[2] = static_cast<u8>(v >> 16); p[3] = 255;
    }
    return px;
}
std::vector<f32> sorted_channel(const FloatImage& img, u32 x0, u32 y0, u32 n, bool vertical) {
    std::vector<f32> v;
    for (u32 i = 0; i < n; ++i) v.push_back(vertical ? img.v(x0, y0 + i).x : img.v(x0 + i, y0).x);
    std::sort(v.begin(), v.end());
    return v;
}
f32 sort_diff(const FloatImage& a, const FloatImage& b) {
    f32 d = 0.0f;
    for (usize i = 0; i < a.px.size() && i < b.px.size(); ++i) d = std::max(d, std::fabs(a.px[i] - b.px[i]));
    return d;
}
} // namespace

AUREA_TEST(Gpu, PixelSortIsAPermutationOfEachLineInBothAxes) {
    AUREA_REQUIRE_GPU();
    Scene s(96, 48);
    const auto id = s.image(sort_noise_image(96, 48), 48, 24);
    const auto original = s.render();
    auto& e = s.add_effect(id, effect_keys::kPixelSort);
    e.params[0].constant = ParamValue::scalar(20);
    e.params[1].constant = ParamValue::scalar(85);
    e.params[2].constant = ParamValue::scalar(40);
    e.params[3].constant = ParamValue::scalar(30);
    for (u32 dir : {0u, 1u}) {
        e.params[4].constant = ParamValue::scalar(static_cast<f32>(dir));
        const auto sorted = s.render();
        f32 changed = 0.0f;
        const u32 lines = dir ? 96u : 48u, along = dir ? 48u : 96u;
        for (u32 l = 0; l < lines; l += 5) {
            const auto a = sorted_channel(original, dir ? l : 0, dir ? 0 : l, along, dir == 1);
            const auto b = sorted_channel(sorted, dir ? l : 0, dir ? 0 : l, along, dir == 1);
            for (u32 i = 0; i < along; ++i) AUREA_CHECK_NEAR(a[i], b[i], 1e-3f);
        }
        changed = sort_diff(original, sorted);
        AUREA_CHECK_MSG(changed > 0.05f, "a ordenação devia mexer na imagem");
    }
}

AUREA_TEST(Gpu, PixelSortLengthIsMeasuredInLayerPixelsNotTexels) {
    // Cinza caindo da esquerda para a direita: com comprimento 25 % (32 px),
    // cada intervalo fica crescente e o salto para baixo cai em x = 32, no
    // export e na prévia em 1/2 — antes o comprimento era em texels.
    AUREA_REQUIRE_GPU();
    Scene s(128, 8);
    ImagePixels px = uniform_image(128, 8, 0, 0, 0);
    for (u32 y = 0; y < 8; ++y) for (u32 x = 0; x < 128; ++x)
        for (u32 c = 0; c < 3; ++c) px.rgba[(y * 128 + x) * 4 + c] = static_cast<u8>(250 - x);
    const auto id = s.image(px, 64, 4);
    auto& e = s.add_effect(id, effect_keys::kPixelSort);
    e.params[0].constant = ParamValue::scalar(0);
    e.params[1].constant = ParamValue::scalar(100);
    e.params[2].constant = ParamValue::scalar(25);
    e.params[3].constant = ParamValue::scalar(0);
    const auto full = s.render(FrameIndex{0}, 1, true);
    AUREA_CHECK(full.v(30, 4).x < full.v(31, 4).x);
    AUREA_CHECK_MSG(full.v(31, 4).x > full.v(32, 4).x + 0.05f, "o intervalo devia acabar em x = 32");
    const auto half = s.render(FrameIndex{0}, 2, false);
    AUREA_CHECK(half.v(14, 2).x < half.v(15, 2).x);
    AUREA_CHECK_MSG(half.v(15, 2).x > half.v(16, 2).x + 0.05f, "na prévia em 1/2 o corte cai no mesmo px da camada");
}

AUREA_TEST(Gpu, PixelSortAngleAndRadialLeaveUntouchedPixelsExact) {
    AUREA_REQUIRE_GPU();
    Scene s(96, 96);
    ImagePixels px = sort_noise_image(96, 96);
    for (u32 y = 0; y < 96; ++y) for (u32 x = 0; x < 48; ++x) {
        u8* p = &px.rgba[(static_cast<usize>(y) * 96 + x) * 4];
        p[0] = p[1] = p[2] = 4;   // escuro: fora do limiar
    }
    const auto id = s.image(px, 48, 48);
    const auto original = s.render();
    auto& e = s.add_effect(id, effect_keys::kPixelSort);
    e.params[0].constant = ParamValue::scalar(12);
    e.params[1].constant = ParamValue::scalar(100);
    e.params[2].constant = ParamValue::scalar(100);
    e.params[3].constant = ParamValue::scalar(0);
    for (u32 dir : {2u, 3u, 4u}) {
        e.params[4].constant = ParamValue::scalar(static_cast<f32>(dir));
        const auto img = s.render();
        f32 dark = 0.0f;
        for (u32 y = 4; y < 92; ++y) for (u32 x = 2; x < 40; ++x) dark = std::max(dark, std::fabs(img.v(x, y).x - original.v(x, y).x));
        AUREA_CHECK_MSG(dark < 1e-3f, "a metade escura (fora do limiar) devia ficar intacta");
        AUREA_CHECK_MSG(sort_diff(img, original) > 0.05f, "a metade clara devia ser ordenada");
    }
}

AUREA_TEST(Gpu, PixelSortReportsFullHdGpuCost) {
    AUREA_REQUIRE_GPU();
    Scene s(1920, 1080);
    const auto id = s.image(sort_noise_image(480, 270), 960, 540, 4.0f);
    auto& e = s.add_effect(id, effect_keys::kPixelSort);
    for (u32 dir : {0u, 4u}) {
        e.params[4].constant = ParamValue::scalar(static_cast<f32>(dir));
        (void)s.render(FrameIndex{0}, 1, true);
        Gpu& g = gpu();
        RenderSettings rs;
        rs.gpuTimers = true;
        rs.finalQuality = true;
        OffscreenTarget off{g.target(1920, 1080), 1920, 1080};
        f32 best = 1e9f;
        static u64 frame = 930000;
        for (int r = 0; r < 6; ++r) {
            FrameSnapshot snap;
            FrameStats stats;
            RenderTimings timings;
            g.renderer.prepare(*s.comp, s.project, FrameIndex{r}, &s.media, &Scene::lookup, &s, rs, ++frame, 0,
                               DecodeMode::Still, 1.0f, snap);
            AUREA_CHECK(g.renderer.render(snap, rs, &off, stats, timings).ok());
            g.backend.wait_idle();
            if (timings.gpuMeasured && timings.gpuEffectsMs > 0.0f) best = std::min(best, timings.gpuEffectsMs);
        }
        std::printf("\n    ordenar pixels 1080p %s: GPU dos efeitos %.2f ms", dir ? "angulo 30" : "horizontal", best);
    }
    std::printf("\n");
}

AUREA_TEST(Gpu, LensBlurRetainsPremultipliedEnergyAtTransparentEdges) {
    AUREA_REQUIRE_GPU();
    Scene s(192,192);
    auto id=s.image(uniform_image(16,16,255,255,255),96,96);
    const auto original=s.render();
    auto& e=s.add_effect(id,effect_keys::kLensBlur);
    e.params[0].constant=ParamValue::scalar(18);
    e.params[1].constant=ParamValue::scalar(0);
    const auto blurred=s.render();
    AUREA_CHECK(blurred.v(108,96).x>.001f);
    AUREA_CHECK(blurred.v(96,96).x<.95f);
    AUREA_CHECK_NEAR(blurred.mean().x,original.mean().x,original.mean().x*.08f);
}

AUREA_TEST(Gpu, HotspotsThresholdAndSaturationAreFunctional) {
    AUREA_REQUIRE_GPU();
    Scene s(64,64);
    auto id=s.image(uniform_image(64,64,240,100,40),32,32);
    auto& e=s.add_effect(id,"aurea.light.hotspots");
    e.params[0].constant=ParamValue::scalar(0);
    e.params[1].constant=ParamValue::scalar(1);
    e.params[3].constant=ParamValue::scalar(0);
    auto gray=s.render().v(32,32);
    AUREA_CHECK_NEAR(gray.x,gray.y,.001f); AUREA_CHECK_NEAR(gray.y,gray.z,.001f);
    AUREA_CHECK(gray.x>.01f);
    e.params[0].constant=ParamValue::scalar(100);
    AUREA_CHECK_NEAR(s.render().mean().x,0,.0001f);
}

AUREA_TEST(Gpu, SharpenOvershootsAtEdges) {
    AUREA_REQUIRE_GPU();
    Scene s(64, 64);
    ImagePixels px = uniform_image(64, 64, 64, 64, 64);
    for (u32 y = 0; y < 64; ++y) for (u32 x = 32; x < 64; ++x) {
        u8* p = &px.rgba[(static_cast<usize>(y) * 64 + x) * 4];
        p[0] = p[1] = p[2] = 192;
    }
    const LayerId id = s.image(px, 32, 32);
    s.add_effect(id, effect_keys::kSharpen).params[0].constant.v[0] = 200.0f;
    const FloatImage img = s.render();
    AUREA_CHECK(img.v(32, 32).x > srgb_decode(192 / 255.0f) + 0.02f);
    AUREA_CHECK(img.v(31, 32).x < srgb_decode(64 / 255.0f) - 0.005f);
    AUREA_CHECK_NEAR(img.v(50, 32).x, srgb_decode(192 / 255.0f), 0.003);   // longe da borda, intacto
}

// =============================================================================
// Motion Tile — regressão visual dos defeitos antigos
// =============================================================================
AUREA_TEST(Gpu, MotionTileCoversTheFrameWhenTheLayerShrinks) {
    // "Não ladrilha no preview": com a layer em 50%, o quadro inteiro tem de
    // ficar coberto — nenhum pixel de fundo.
    AUREA_REQUIRE_GPU();
    Scene s(256, 144);
    const LayerId id = s.image(quadrants(128, 72), 128, 72, 0.5f);
    s.add_effect(id, effect_keys::kMotionTile);
    const FloatImage img = s.render();
    u32 background = 0;
    for (u32 y = 0; y < img.height; y += 3) {
        for (u32 x = 0; x < img.width; x += 3) {
            const Vec4 v = img.v(x, y);
            if (v.x + v.y + v.z < 0.01f) ++background;
        }
    }
    AUREA_CHECK_EQ(background, static_cast<u32>(0));
}

AUREA_TEST(Gpu, MotionTileCentralCopyIsTheLayerUntouched) {
    // "Dá zoom para baixo" / "muda a posição da layer": a cópia central sai
    // IDÊNTICA à layer sem efeito — mesmo lugar, mesmo tamanho.
    AUREA_REQUIRE_GPU();
    Scene s(256, 144);
    const LayerId id = s.image(reference_image(128, 72), 128, 72, 0.5f);
    const FloatImage plain = s.render();
    s.add_effect(id, effect_keys::kMotionTile);
    const FloatImage tiled = s.render();
    f32 worst = 0.0f;
    for (u32 y = 38; y < 106; ++y) {           // a caixa da layer: 64x36 em (96,54)
        for (u32 x = 97; x < 159; ++x) {
            if (y < 55 || y > 88) continue;
            for (int c = 0; c < 3; ++c) worst = std::fmax(worst, std::fabs(plain.at(x, y)[c] - tiled.at(x, y)[c]));
        }
    }
    AUREA_CHECK(worst < 0.01f);
}

AUREA_TEST(Gpu, MotionTileRepeatsAtTheTilePeriod) {
    AUREA_REQUIRE_GPU();
    Scene s(256, 144);
    const LayerId id = s.image(reference_image(256, 144), 128, 72);
    EffectInstance& mt = s.add_effect(id, effect_keys::kMotionTile);
    mt.params[motion_tile::kTileWidth].constant.v[0] = 50.0f;
    mt.params[motion_tile::kTileHeight].constant.v[0] = 50.0f;
    const FloatImage img = s.render();
    f32 worst = 0.0f;
    for (u32 y = 10; y < 60; y += 3) {
        for (u32 x = 10; x < 118; x += 3) {
            for (int c = 0; c < 3; ++c) worst = std::fmax(worst, std::fabs(img.at(x, y)[c] - img.at(x + 128, y)[c]));
        }
    }
    AUREA_CHECK(worst < 0.01f);
}

AUREA_TEST(Gpu, MotionTileMirrorFlipsTheNeighborTile) {
    AUREA_REQUIRE_GPU();
    Scene s(256, 144);
    const LayerId id = s.image(reference_image(256, 144), 128, 72);
    EffectInstance& mt = s.add_effect(id, effect_keys::kMotionTile);
    mt.params[motion_tile::kTileWidth].constant.v[0] = 50.0f;
    mt.params[motion_tile::kTileHeight].constant.v[0] = 50.0f;
    mt.params[motion_tile::kMirror].constant.v[0] = 1.0f;
    const FloatImage img = s.render();
    // A grade de ladrilhos começa em -64 (centro 0.5, tile 0.5): as emendas
    // ficam em x = 64 e 192. Espelhada, a coluna 64-k repete em 64+k-1.
    f32 worst = 0.0f;
    for (u32 k = 1; k < 30; ++k) {
        for (int c = 0; c < 3; ++c) worst = std::fmax(worst, std::fabs(img.at(64 - k, 40)[c] - img.at(64 + k - 1, 40)[c]));
    }
    AUREA_CHECK(worst < 0.02f);
}

// =============================================================================
// Golden frames
// =============================================================================
AUREA_TEST(Gpu, GoldenTransform) {
    AUREA_REQUIRE_GPU();
    Scene s(256, 144);
    const LayerId id = s.image(reference_image(128, 72), 140, 70, 1.2f);
    s.comp->layer(id)->transform.rotation = Vec3{0, 0, 20};
    check_golden("transform", s.render());
}

AUREA_TEST(Gpu, GoldenGaussianBlur) {
    AUREA_REQUIRE_GPU();
    Scene s(256, 144);
    const LayerId id = s.image(reference_image(128, 72), 128, 72, 1.5f);
    s.add_effect(id, effect_keys::kGaussianBlur).params[0].constant.v[0] = 9.0f;
    check_golden("gaussian_blur", s.render());
}

AUREA_TEST(Gpu, GoldenGlow) {
    AUREA_REQUIRE_GPU();
    Scene s(256, 144);
    const LayerId id = s.image(reference_image(128, 72), 128, 72, 1.5f);
    EffectInstance& g = s.add_effect(id, effect_keys::kGlow);
    // A referência é do desenho anterior (algoritmo 0) com o limiar que ele
    // gravava (60 %): continua igual para os projetos antigos.
    g.params[0].constant.v[0] = 60.0f;
    g.params[4].constant.v[0] = 0.0f;
    g.params[1].constant.v[0] = 20.0f;
    g.params[2].constant.v[0] = 1.5f;
    check_golden("glow", s.render());
}

AUREA_TEST(Gpu, GoldenExposure) {
    AUREA_REQUIRE_GPU();
    Scene s(256, 144);
    const LayerId id = s.image(reference_image(128, 72), 128, 72, 1.5f);
    s.add_effect(id, effect_keys::kExposure).params[0].constant.v[0] = -1.0f;
    check_golden("exposure", s.render());
}

AUREA_TEST(Gpu, GoldenMotionTile) {
    AUREA_REQUIRE_GPU();
    Scene s(256, 144);
    const LayerId id = s.image(reference_image(128, 72), 110, 80, 0.6f);
    s.comp->layer(id)->transform.rotation = Vec3{0, 0, 15};
    EffectInstance& mt = s.add_effect(id, effect_keys::kMotionTile);
    mt.params[motion_tile::kTileWidth].constant.v[0] = 70.0f;
    mt.params[motion_tile::kMirror].constant.v[0] = 1.0f;
    mt.params[motion_tile::kPhase].constant.v[0] = 90.0f;
    check_golden("motion_tile", s.render());
}

// =============================================================================
// Performance e ciclo de vida no backend real
// =============================================================================
AUREA_TEST(MemoryPressureGpu, IncrementalCompositionPreservesEveryBlendedMotionBlurPixel) {
    AUREA_REQUIRE_GPU();
    Scene scene(96, 64);
    scene.comp->set_background(Color{.08f, .12f, .2f, .7f});
    scene.comp->motion_blur().enabled = true;
    for (u32 i = 0; i < 24; ++i) {
        const auto id = scene.solid(40, 30, Vec4{f32(i % 3) * .35f + .1f, .2f, .8f, .3f},
                                    24 + f32(i % 6) * 8, 20 + f32(i / 6) * 8);
        auto* layer = scene.comp->layer(id); layer->motionBlur = true;
        layer->transform.opacity = .45f;
        layer->tracks.get_or_create(TrackProperty::RotationZ).set(FrameIndex{0}, -60);
        layer->tracks.get_or_create(TrackProperty::RotationZ).set(FrameIndex{60}, 60);
        scene.add_effect(id, effect_keys::kGaussianBlur).params[0].constant.v[0] = 2;
    }
    // Inject a directed adjustment with no targets after prepare (empty model
    // adjustments are normally culled). It forces the original complete-stack
    // compositor without modifying the draws.
    auto render = [&](u32 den, bool incremental) {
        auto& g = gpu();
        RenderSettings settings; settings.previewDenominator = den;
        settings.finalQuality = den == 1; settings.dither = false;
        FrameSnapshot snapshot;
        g.renderer.prepare(*scene.comp, scene.project, FrameIndex{30}, nullptr, nullptr, nullptr,
                           settings, 1, 0, DecodeMode::Still, 1, snapshot);
        if (!incremental) {
            snapshot.layers.emplace_back();
            snapshot.layers.back().source.kind = LayerSource::Kind::Adjustment;
            snapshot.layers.back().adjustScope = 2;
            snapshot.plans.emplace_back();
        }
        const u32 w = 96 / den, h = 64 / den;
        OffscreenTarget target{g.target(w, h), w, h};
        FrameStats stats; RenderTimings timings;
        AUREA_CHECK(g.renderer.render(snapshot, settings, &target, stats, timings).ok());
        g.backend.wait_idle();
        std::vector<u16> half(usize(w) * h * 4);
        AUREA_CHECK(g.backend.read_texture(target.texture, half.data(), w * 8).ok());
        std::vector<f32> pixels(half.size());
        for (usize i = 0; i < half.size(); ++i) pixels[i] = half_to_float(half[i]);
        return pixels;
    };
    const auto blended = scene.comp->order().at(5);
    const auto adjustment = scene.comp->add_layer(LayerKind::Adjustment, "overall color");
    scene.add_effect(adjustment, effect_keys::kGaussianBlur).params[0].constant.v[0] = 1;
    for (const bool mixed : {false, true}) for (const u32 den : {1u, 2u}) {
        scene.comp->layer(blended)->blendMode = mixed ? BlendMode::Screen : BlendMode::Normal;
        scene.comp->layer(adjustment)->visible = mixed;
        const auto reference = render(den, false);
        const auto unbatched = gpu().renderer.graph_stats().transientBytes;
        const auto incremental = render(den, true);
        AUREA_CHECK(gpu().renderer.graph_stats().transientBytes < unbatched / 2);
        AUREA_CHECK_EQ(incremental.size(), reference.size());
        f32 difference = 0;
        for (usize i = 0; i < incremental.size(); ++i)
            difference = std::max(difference, std::fabs(incremental[i] - reference[i]));
        AUREA_CHECK(difference <= .001f);
    }
}

AUREA_TEST(MotionBlurGpu, MotionTileCoversEverySampleOfAFastZoom) {
    AUREA_REQUIRE_GPU();
    for (bool viaEffect : {false, true}) {
        Scene s(160, 90);
        s.comp->set_transparent_background(true);
        s.comp->set_duration(FrameIndex{15});
        const auto id = s.image(uniform_image(160, 90, 220, 220, 220), 80, 45);
        auto* layer = s.comp->layer(id);
        auto& tile = s.add_effect(id, effect_keys::kMotionTile);
        tile.params[motion_tile::kMirror].constant = ParamValue::boolean(true);
        if (viaEffect) {
            const auto& transform = s.add_effect(id, effect_keys::kTransform);
            const auto* parameters = gpu().effects.params(transform.type);
            const auto scale = parameters->find("scale");
            for (u32 axis : {0u, 1u}) {
                auto& track = layer->tracks.get_or_create(TrackProperty::EffectParam,
                    transform.id, param_track_key(scale, axis));
                track.set(FrameIndex{0}, 400.f);
                track.set(FrameIndex{1}, 35.f);
            }
        } else {
            for (const auto prop : {TrackProperty::ScaleX, TrackProperty::ScaleY}) {
                auto& track = layer->tracks.get_or_create(prop);
                track.set(FrameIndex{0}, 4.f);
                track.set(FrameIndex{1}, .35f);
            }
        }
        auto& blur = s.comp->motion_blur();
        blur.enabled = true;
        blur.shutterAngle = 202.1f;
        blur.shutterPhase = 50.f;
        blur.samples = 29;
        blur.adaptiveLimit = 202;
        layer->transform.motionBlurAmount = 2.57f;
        for (bool finalQuality : {false, true}) {
            layer->motionBlur = false;
            const auto sharp = s.render(FrameIndex{0}, 1, finalQuality);
            layer->motionBlur = true;
            const auto exposure = s.render(FrameIndex{0}, 1, finalQuality);
            for (const auto point : {Vec2{2, 2}, Vec2{157, 2}, Vec2{2, 87}, Vec2{157, 87}, Vec2{80, 45}}) {
                const auto x = static_cast<u32>(point.x), y = static_cast<u32>(point.y);
                AUREA_CHECK(sharp.v(x, y).w > .99f);
                AUREA_CHECK_NEAR(exposure.v(x, y).w, sharp.v(x, y).w, .02f);
                AUREA_CHECK_NEAR(exposure.v(x, y).x, sharp.v(x, y).x, .02f);
            }
        }
    }
}

AUREA_TEST(MotionBlurGpu, CroppedAccumulatorMatchesEveryFullFramePixel) {
    AUREA_REQUIRE_GPU();
    Scene scene(320,180);
    scene.comp->set_background(Color{.08f,.12f,.2f,.7f});
    scene.comp->motion_blur().enabled = true;
    scene.comp->motion_blur().samples = scene.comp->motion_blur().adaptiveLimit = 64;
    const auto id = scene.image(reference_image(40,30),75,70);
    auto* layer = scene.comp->layer(id);
    layer->motionBlur = true; layer->transform.opacity = .45f;
    layer->tracks.get_or_create(TrackProperty::PositionX).set(FrameIndex{0},10.25f);
    layer->tracks.get_or_create(TrackProperty::PositionX).set(FrameIndex{60},120.75f);
    layer->tracks.get_or_create(TrackProperty::RotationZ).set(FrameIndex{0},-60);
    layer->tracks.get_or_create(TrackProperty::RotationZ).set(FrameIndex{60},60);
    scene.add_effect(id,effect_keys::kGaussianBlur).params[0].constant.v[0] = 3;
    scene.add_effect(id,effect_keys::kTransform).params[3].constant.v[0] = 23;
    // The static translucent layer behind the trail exposes incorrect crop
    // placement, opaque clears, repeated opacity and nontransparent padding.
    scene.solid(32,24,Vec4{.9f,.3f,.1f,.4f},75,70);
    const auto textId = scene.comp->add_layer(LayerKind::Text,"animated glyph exposure");
    auto* textLayer = scene.comp->layer(textId);
    textLayer->text.content = "BLUR"; textLayer->text.size = 24;
    textLayer->transform.position = Vec3{230,110,0}; textLayer->motionBlur = true;
    TextAnimator animator; animator.props = kTextPropPosition;
    textLayer->text.animators.push_back(animator);
    textLayer->tracks.get_or_create(TrackProperty::TextAnimParam,0,text::kPosX).set(FrameIndex{0},-10);
    textLayer->tracks.get_or_create(TrackProperty::TextAnimParam,0,text::kPosX).set(FrameIndex{60},10);
    for (u32 den : {1u,2u}) for (FrameIndex time : {FrameIndex{0},FrameIndex{30},FrameIndex{60}}) {
        auto& r = gpu().renderer;
        r.set_motion_blur_crop_enabled(false);
        const auto full = scene.render(time,den,true);
        const auto fullBytes = r.graph_stats().transientBytes;
        AUREA_CHECK(!r.take_incomplete());
        r.set_motion_blur_crop_enabled(true);
        const auto cropped = scene.render(time,den,true);
        AUREA_CHECK(!r.take_incomplete());
        AUREA_CHECK(r.graph_stats().transientBytes < fullBytes);
        r.shaders().set_test_failing_shader(ShaderId::composite_layer_motion_vert);
        const auto unbatched = scene.render(time,den,true);
        r.shaders().set_test_failing_shader(ShaderId::Count);
        AUREA_CHECK(!r.take_incomplete());
        AUREA_CHECK(unbatched.px == cropped.px);
        AUREA_CHECK_EQ(full.px.size(),cropped.px.size());
        f32 difference = 0;
        for (usize i = 0; i < full.px.size(); ++i)
            difference = std::max(difference,std::fabs(full.px[i]-cropped.px[i]));
        std::printf("    crop den%u frame%lld: max RGBA error %.6f\n",den,
            static_cast<long long>(time.value),difference);
        AUREA_CHECK(difference <= .001f);
    }
}

#include "BoundedSceneExposureGpu.inl"
#include "VelocityMotionBlurGpu.inl"
#include "TemporalReconstructionGpu.inl"

AUREA_TEST(Gpu, SteadyPlaybackCreatesNoTexturesAndMeasuresGpu) {
    AUREA_REQUIRE_GPU();
    Scene s(256, 144);
    SyntheticConfig cfg;
    cfg.width = 128;
    cfg.height = 72;
    const LayerId v = s.video(cfg, 128, 72, 2.0f);
    s.add_effect(v, effect_keys::kGaussianBlur).params[0].constant.v[0] = 8.0f;
    const LayerId top = s.image(reference_image(64, 36), 180, 40);
    s.add_effect(top, effect_keys::kGlow);
    for (u32 f = 0; f < 4; ++f) (void)s.render(FrameIndex{f});
    const u32 alive = gpu().backend.memory_stats().textureCount;
    for (u32 f = 4; f < 24; ++f) {
        (void)s.render(FrameIndex{f});
        AUREA_CHECK_EQ(gpu().renderer.pool_stats().createdThisFrame, static_cast<u32>(0));
    }
    // Texturas vivas estáveis (os planos de vídeo e o pool não crescem).
    AUREA_CHECK(gpu().backend.memory_stats().textureCount <= alive + 1);
    GpuTiming t[64];
    f32 total = 0;
    const u32 n = gpu().backend.read_gpu_timings(t, 64, &total);
    if (gpu().backend.capabilities().timestampQueries) {
        AUREA_CHECK(n > 0);
        AUREA_CHECK(total > 0.0f);
    }
}

AUREA_TEST(Gpu, EngineImportsSeeksAndScrubsARealVideoPipeline) {
    // O fluxo inteiro, sem Android: Engine + MediaManager (vídeo sintético) +
    // playback + FrameGraph + Vulkan, lendo o pixel para saber QUAL frame saiu.
    AUREA_REQUIRE_GPU();
    SyntheticConfig cfg;
    cfg.width = 96;
    cfg.height = 54;
    cfg.frameCount = 300;
    cfg.pattern = SyntheticPattern::FrameGray;
    SyntheticFactory factory(cfg);

    Engine e;
    EngineConfig ec;
    ec.backend = new vk::Backend();
    ec.backendConfig.framesInFlight = 2;
    ec.mediaFactory = &factory;
    ec.workerCount = 2;
    ec.disableAutosave = true;
    AUREA_CHECK(e.initialize(ec).ok());
    AUREA_CHECK(e.gpu() != nullptr);
    AUREA_CHECK(e.new_project(1920, 1080, 60.0, "e2e").ok());

    VideoImport imp;
    imp.sourcePath = "sintetico";
    imp.displayName = "clipe";
    auto layer = e.import_video(imp);
    AUREA_CHECK(layer.ok());
    // Import preserves the chosen project size/rate and extends its duration.
    const Composition* c = e.project()->timeline().composition(e.project()->timeline().current());
    AUREA_CHECK_EQ(c->width(), static_cast<u32>(1920));
    AUREA_CHECK_NEAR(c->fps(), 60.0, 1e-9);
    AUREA_CHECK_EQ(c->duration().value, static_cast<i64>(600));

    TextureDesc d;
    d.width = 96;
    d.height = 54;
    d.format = SurfaceFormat::RGBA16F;
    d.renderTarget = true;
    d.transferSrc = true;
    const TextureHandle target = *e.gpu()->create_texture(d);
    std::vector<u16> half(96 * 54 * 4);
    auto shown_code = [&]() {
        AUREA_CHECK(e.render_offscreen(target, 96, 54).ok());
        AUREA_CHECK(e.gpu()->read_texture(target, half.data(), 96 * 8).ok());
        const f32 lin = half_to_float(half[(27 * 96 + 48) * 4]);
        return srgb_encode(lin) * 219.0f + 16.0f;
    };

    AUREA_CHECK_NEAR(shown_code(), frame_gray_code(0), 0.5);

    Command seek;
    seek.type = CommandType::PlaybackSeek;
    seek.seek.time = tick_at(FrameIndex{150}, 30.0);
    AUREA_CHECK(e.submit_commands(&seek, 1) == 1);
    AUREA_CHECK_NEAR(shown_code(), frame_gray_code(150), 0.5);

    // Scrub: 12 posições de uma vez (o dedo foi mais rápido que o decode).
    Command batch[14];
    batch[0].type = CommandType::PlaybackScrubBegin;
    for (u32 i = 0; i < 12; ++i) {
        batch[1 + i].type = CommandType::PlaybackScrub;
        batch[1 + i].seek.time = tick_at(FrameIndex{160 + i * 3}, 30.0);
    }
    batch[13].type = CommandType::PlaybackScrubEnd;
    AUREA_CHECK_EQ(e.submit_commands(batch, 14), static_cast<u32>(14));
    AUREA_CHECK_NEAR(shown_code(), frame_gray_code(160 + 11 * 3), 0.5);
    // Os alvos intermediários não custaram um seek cada.
    AUREA_CHECK(factory.last.load() && factory.last.load()->seeks.load() <= 3);

    // Efeito aplicado pela fronteira de comandos (como a UI faz).
    Command add;
    add.type = CommandType::EffectAdd;
    add.effect_add.layer = LayerId::unpack(*layer);
    add.effect_add.effectType = effect_type_id(effect_keys::kExposure);
    add.effect_add.index = kInvalidIndex;
    AUREA_CHECK(e.submit_commands(&add, 1) == 1);
    Command param;
    param.type = CommandType::EffectSetParam;
    param.effect_param.layer = LayerId::unpack(*layer);
    param.effect_param.effect = EffectId{0, 0};
    param.effect_param.paramIndex = 0;
    param.effect_param.value = 1.0f;
    AUREA_CHECK(e.submit_commands(&param, 1) == 1);
    const f32 base = (static_cast<f32>(frame_gray_code(193)) - 16.0f) / 219.0f;
    const f32 expected = srgb_encode(srgb_decode(base) * 2.0f) * 219.0f + 16.0f;
    AUREA_CHECK_NEAR(shown_code(), expected, 0.8);

    bridge::PerfPOD perf;
    e.fill_perf(perf);
    e.gpu()->destroy_texture(target);
    e.shutdown();
}


// -----------------------------------------------------------------------------
// 3D no renderer do Aurea (5A): import → layer → frame.
// -----------------------------------------------------------------------------
namespace {

std::string gltf_data(const char* rel) { return std::string(AUREA_TEST_DATA_DIR) + "/gltf/" + rel; }

bool file_exists(const std::string& p) {
    std::FILE* f = std::fopen(p.c_str(), "rb");
    if (f) std::fclose(f);
    return f != nullptr;
}

/// Um triângulo glTF de um lado só, virado para +Z (para quem olha do lado
/// +Z, que é onde o observador do glTF fica) ou para −Z. Buffer em base64
/// dentro do JSON — o teste não depende de arquivo externo.
std::string write_triangle_gltf(bool facingViewer, f32 r, f32 g, f32 b, bool unlit = true, bool cutout = false) {
    const f32 pos[9] = {-0.5f, -0.5f, 0.0f, 0.5f, -0.5f, 0.0f, 0.0f, 0.5f, 0.0f};
    const u16 idx[3] = {0, static_cast<u16>(facingViewer ? 1 : 2), static_cast<u16>(facingViewer ? 2 : 1)};
    std::vector<u8> bin(36 + 6 + 2);
    std::memcpy(bin.data(), pos, 36);
    std::memcpy(bin.data() + 36, idx, 6);
    if (cutout) {
        const f32 uv[6] = {0, 1, 1, 1, 0.5f, 0};
        const usize offset = bin.size();
        bin.resize(offset + sizeof(uv));
        std::memcpy(bin.data() + offset, uv, sizeof(uv));
        AUREA_CHECK(write_png("cutout-transparent.png", Image8{2, 2, std::vector<u8>(16, 0)}));
    }
    static const char* b64 = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string enc;
    for (usize i = 0; i < bin.size(); i += 3) {
        const u32 v = (static_cast<u32>(bin[i]) << 16) | (i + 1 < bin.size() ? static_cast<u32>(bin[i + 1]) << 8 : 0u)
                    | (i + 2 < bin.size() ? bin[i + 2] : 0u);
        enc += b64[(v >> 18) & 63];
        enc += b64[(v >> 12) & 63];
        enc += i + 1 < bin.size() ? b64[(v >> 6) & 63] : '=';
        enc += i + 2 < bin.size() ? b64[v & 63] : '=';
    }
    char material[512];
    if (cutout) {
        std::snprintf(material, sizeof(material),
            R"({"alphaMode":"MASK","alphaCutoff":0.5,"doubleSided":true,"pbrMetallicRoughness":{"baseColorFactor":[%f,%f,%f,1],"baseColorTexture":{"index":0}}})",
            r, g, b);
    } else if (unlit) {
        std::snprintf(material, sizeof(material),
            R"({"pbrMetallicRoughness":{"baseColorFactor":[%f,%f,%f,1],"metallicFactor":0,"roughnessFactor":1},"extensions":{"KHR_materials_unlit":{}}})", r, g, b);
    } else {
        std::snprintf(material, sizeof(material),
            R"({"pbrMetallicRoughness":{"baseColorFactor":[0,0,0,1],"metallicFactor":0,"roughnessFactor":1},"emissiveFactor":[%f,%f,%f]})", r, g, b);
    }
    char json[2048];
    std::snprintf(json, sizeof(json),
        R"({"asset":{"version":"2.0"},"scene":0,"scenes":[{"nodes":[0]}],"nodes":[{"mesh":0}],)"
        R"("meshes":[{"primitives":[{"attributes":{"POSITION":0%s},"indices":1,"material":0}]}],)"
        R"("materials":[%s],%s%s)"
        R"("buffers":[{"byteLength":%u,"uri":"data:application/octet-stream;base64,%s"}],)"
        R"("bufferViews":[{"buffer":0,"byteOffset":0,"byteLength":36},{"buffer":0,"byteOffset":36,"byteLength":6}%s],)"
        R"("accessors":[{"bufferView":0,"componentType":5126,"count":3,"type":"VEC3","min":[-0.5,-0.5,0],"max":[0.5,0.5,0]},)"
        R"({"bufferView":1,"componentType":5123,"count":3,"type":"SCALAR"}%s]})",
        cutout ? R"(,"TEXCOORD_0":2)" : "", material,
        unlit ? R"("extensionsUsed":["KHR_materials_unlit"],)" : "",
        cutout ? R"("images":[{"uri":"cutout-transparent.png"}],"textures":[{"source":0}],)" : "",
        static_cast<unsigned>(bin.size()), enc.c_str(),
        cutout ? R"(,{"buffer":0,"byteOffset":44,"byteLength":24})" : "",
        cutout ? R"(,{"bufferView":2,"componentType":5126,"count":3,"type":"VEC2"})" : "");
    const std::string path = std::string("aurea_teste_triangulo_") + (facingViewer ? "frente" : "costas")
        + (cutout ? "_recorte" : unlit ? "" : "_emissivo") + ".gltf";
    std::FILE* f = std::fopen(path.c_str(), "wb");
    std::fwrite(json, 1, std::strlen(json), f);
    std::fclose(f);
    return path;
}

struct Scene3DRig {
    Engine e;
    explicit Scene3DRig(u32 w = 256, u32 h = 144, bool reloadImages = false) {
        EngineConfig ec;
        ec.backend = new vk::Backend();
        ec.backendConfig.enableValidation = false;
        ec.disableAutosave = true;
        ec.workerCount = 2;
        if(reloadImages) ec.imageLoader=[](const char* path,ImagePixels& out,void*) {
            Image8 image;if(!read_png(path,image))return false;
            out.width=image.width;out.height=image.height;out.rgba=std::move(image.rgba);return true;
        };
        AUREA_CHECK(e.initialize(ec).ok());
        AUREA_CHECK(e.new_project(w, h, 30.0, nullptr).ok());
    }
    ~Scene3DRig() { e.shutdown(); }
    Image8 capture(u32 maxDim, bool preview = false) {
        Image8 img;
        std::vector<u8> rgba;
        u32 w = 0, h = 0;
        const Status status = retry_capture([&] {
            return preview ? e.capture_preview_frame_rgba(maxDim, rgba, w, h)
                           : e.capture_frame_rgba(maxDim, rgba, w, h);
        });
        AUREA_CHECK_MSG(status.ok(), std::string(status.message()).c_str());
        // A falha já está contada: imagem preta em vez de ponteiro nulo para quem mede os pixels.
        if (rgba.size() < static_cast<usize>(w) * h * 4) rgba.assign(static_cast<usize>(w) * h * 4, 0);
        img.width = w;
        img.height = h;
        img.rgba = std::move(rgba);
        return img;
    }
};

/// Fração de pixels que diferem do fundo (preto da composição).
f32 coverage(const Image8& img) {
    u32 n = 0;
    for (u32 y = 0; y < img.height; ++y) {
        for (u32 x = 0; x < img.width; ++x) {
            const u8* p = img.at(x, y);
            if (p[0] > 8 || p[1] > 8 || p[2] > 8) ++n;
        }
    }
    return static_cast<f32>(n) / static_cast<f32>(std::max(1u, img.width * img.height));
}

} // namespace

AUREA_TEST(SceneCutsGpu, GroupingCompleteLitScenePreservesStudioFloorAndPixels) {
    AUREA_REQUIRE_GPU();
    Scene3DRig rig(320, 180);
    AUREA_CHECK(rig.e.set_studio_environment(1).ok());
    // Matches Android/iOS's studio preset action, including its floor.
    AUREA_CHECK(rig.e.set_scene_floor(1, .18f, .18f, .18f, .2f, .5f));
    const auto cube = rig.e.add_shape3d(0, "Lit cube");
    const auto light = rig.e.add_light(1);
    AUREA_CHECK(cube.ok() && light.ok()); if (!cube.ok() || !light.ok()) return;
    const auto before = rig.capture(320);
    const u64 ids[]{*cube, *light};
    const auto group = rig.e.precompose(ids, 2);
    AUREA_CHECK(group.ok()); if (!group.ok()) return;
    const auto after = rig.capture(320);
    u32 difference = 0, changed = 0;
    for (usize i = 0; i < before.rgba.size(); ++i) {
        const u32 delta = static_cast<u32>(std::abs(static_cast<int>(before.rgba[i]) - after.rgba[i]));
        difference = std::max(difference, delta); changed += delta > 3;
    }
    std::printf("    grouped studio max difference=%u, changed channels=%u\n", difference, changed);
    AUREA_CHECK(difference <= 3);
}

AUREA_TEST(SceneRender1082, NeutralStudioPanoramaShowsWithoutAnImportedImage) {
    AUREA_REQUIRE_GPU();
    Scene3DRig rig(256, 144);
    const Image8 hidden = rig.capture(256);
    AUREA_CHECK(coverage(hidden) < 0.001f);
    AUREA_CHECK(rig.e.set_environment_background(true));
    const Image8 visible = rig.capture(256);
    AUREA_CHECK(coverage(visible) > 0.95f);
    AUREA_CHECK(write_png("build/prompt03/neutral-panorama-1082.png", visible));
    AUREA_CHECK(rig.e.set_environment_background(false));
    AUREA_CHECK(coverage(rig.capture(256)) < 0.001f);
}

AUREA_TEST(SceneRender1082, InvisibleCutoutCannotDarkenTheModelBehindIt) {
    AUREA_REQUIRE_GPU();
    Scene3DRig rig(320, 180);
    const auto cube = rig.e.add_shape3d(0, "Receiver");
    AUREA_CHECK(cube.ok());
    if (!cube.ok()) return;
    ModelImport input;
    input.path = write_triangle_gltf(true, 0.2f, 0.8f, 0.1f, false, true);
    const auto triangle = rig.e.import_model(input);
    AUREA_CHECK(triangle.ok());
    if (!triangle.ok()) return;
    auto& timeline = rig.e.project()->timeline();
    auto* comp = timeline.composition(timeline.current());
    auto* leaf = comp->layer(LayerId::unpack(*triangle));
    leaf->transform.position.z = -65.0f;
    leaf->transform.scale = {0.65f, 0.65f, 0.65f};
    leaf->visible = false;
    const Image8 reference = rig.capture(320);
    leaf->visible = true;
    const Image8 cutout = rig.capture(320);
    AUREA_CHECK(coverage(reference) > 0.02f);
    AUREA_CHECK(reference.rgba.size() == cutout.rgba.size());
    u32 difference = 0;
    for (usize i = 0; i < std::min(reference.rgba.size(), cutout.rgba.size()); ++i) {
        difference = std::max(difference, static_cast<u32>(std::abs(reference.rgba[i] - cutout.rgba[i])));
    }
    std::printf("    recorte transparente: diferenca maxima RGBA %u\n", difference);
    AUREA_CHECK(difference <= 2);
}

AUREA_TEST(Gpu, Scene3DFrontFaceIsVisibleAndBackFaceIsCulled) {
    AUREA_REQUIRE_GPU();
    {
        Scene3DRig rig;
        ModelImport mi;
        mi.path = write_triangle_gltf(true, 1.0f, 0.0f, 0.0f);
        AUREA_CHECK(rig.e.import_model(mi).ok());
        const Image8 img = rig.capture(256);
        // Unlit vermelho puro: o centro da composição é o triângulo.
        const u8* c = img.at(img.width / 2, img.height / 2);
        AUREA_CHECK(c[0] > 240 && c[1] < 10 && c[2] < 10);
        AUREA_CHECK(coverage(img) > 0.05f);
        // Ponta do triângulo PARA CIMA (glTF +Y = cima na tela): a linha de
        // cima do quadro no centro tem menos cobertura que a de baixo.
        u32 top = 0, bottom = 0;
        for (u32 x = 0; x < img.width; ++x) {
            top += img.at(x, img.height * 3 / 10)[0] > 128;
            bottom += img.at(x, img.height * 7 / 10)[0] > 128;
        }
        AUREA_CHECK(top < bottom);
    }
    {
        Scene3DRig rig;
        ModelImport mi;
        mi.path = write_triangle_gltf(false, 0.0f, 1.0f, 0.0f);
        AUREA_CHECK(rig.e.import_model(mi).ok());
        // Face de trás, material de um lado só: nada desenhado.
        AUREA_CHECK_NEAR(coverage(rig.capture(256)), 0.0f, 1e-6f);
    }
}

AUREA_TEST(OptimizationGpu, UnlitModelsSkipBlackBloomAndKeepPixels) {
    AUREA_REQUIRE_GPU();
    Scene3DRig rig(320, 180);
    ModelImport import; import.path = write_triangle_gltf(true, .7f, .3f, .1f);
    AUREA_CHECK(rig.e.import_model(import).ok());
    AUREA_CHECK(rig.e.set_scene3d_bloom(true, .6f, 1.25f));
    const auto on = rig.capture(320);
    const auto onPasses = rig.e.renderer().graph_stats().passesExecuted;
    AUREA_CHECK(rig.e.set_scene3d_bloom(false, .6f, 1.25f));
    const auto off = rig.capture(320);
    const auto offPasses = rig.e.renderer().graph_stats().passesExecuted;
    AUREA_CHECK_EQ(on.rgba.size(), off.rgba.size());
    AUREA_CHECK(on.rgba == off.rgba);
    AUREA_CHECK_EQ(onPasses, offPasses);
    AUREA_CHECK(onPasses <= 6);
    std::printf("\n    unlit 3D: bloom on/off %u/%u passes, pixel-identical\n", onPasses, offPasses);
}

AUREA_TEST(Gpu, Scene3DPickedTexturesChangeTheRender) {
    AUREA_REQUIRE_GPU();
    namespace fx = aurea::test_fixtures;
    // O fluxo do app: importa o FBX/OBJ sozinho (texturas ausentes, lista
    // com os nomes), copia as escolhidas para a pasta do modelo e relê.
    for (int format = 0; format < 2; ++format) {
        const std::string folder = fx::fresh_model_folder(format == 0 ? "aurea_teste_render_tex_obj" : "aurea_teste_render_tex_fbx");
        std::string path;
        if (format == 0) {
            path = fx::write_textured_obj(folder);
            fx::write_picked_mtl(folder, "Verde.png");
        } else {
            path = fx::write_textured_fbx(folder, "Verde.png");
        }
        Scene3DRig rig;
        ModelImport mi;
        mi.path = path;
        const Result<u64> id = rig.e.import_model(mi);
        AUREA_CHECK(id.ok());
        if (!id.ok()) continue;
        const std::vector<std::string> missing = rig.e.model_missing_textures(*id);
        AUREA_CHECK_EQ(missing.size(), 1u);
        if (!missing.empty()) AUREA_CHECK(missing[0] == "Verde.png");
        const std::string target = rig.e.model_folder(*id);
        AUREA_CHECK(!target.empty());
        // O estúdio padrão ficou mais claro (357615535, 1.1.4) e o verde lavava no tone map: meia luz mede a textura.
        AUREA_CHECK(rig.e.set_environment_params(0.5f, 0.0f));
        const Image8 before = rig.capture(256);
        AUREA_CHECK(fx::write_solid_png(target + missing.at(0), 0, 255, 0));
        const Result<u32> left = rig.e.reload_model_textures(*id);
        AUREA_CHECK(left.ok() && *left == 0u);
        AUREA_CHECK(rig.e.model_missing_textures(*id).empty());
        const Image8 after = rig.capture(256);
        // Branco sem textura → verde com textura: o vermelho do centro cai.
        const u8* b = before.at(before.width / 2, before.height / 2);
        const u8* a = after.at(after.width / 2, after.height / 2);
        std::printf("\n    %s centro antes %u,%u,%u depois %u,%u,%u", format == 0 ? "OBJ" : "FBX", b[0], b[1], b[2], a[0], a[1], a[2]);
        AUREA_CHECK(b[0] > 60);
        AUREA_CHECK(a[1] > 40 && a[0] + 40 < b[0] && a[0] * 2 < a[1]);
        // Desfazer volta ao modelo sem textura (o asset antigo continua lá).
        Command undo; undo.type = CommandType::Undo;
        AUREA_CHECK(rig.e.apply_command(undo).ok());
        AUREA_CHECK_EQ(rig.e.model_missing_textures(*id).size(), 1u);
    }
}

AUREA_TEST(Gpu, Scene3DModelsAppearFramedWithPbr) {
    AUREA_REQUIRE_GPU();
    const char* models[] = {"Box.glb", "DamagedHelmet.glb", "MetalRoughSpheres.glb", "BoxTextured/BoxTextured.gltf",
                            "AlphaBlendModeTest.glb", "Fox.glb"};
    for (const char* m : models) {
        const std::string path = gltf_data(m);
        if (!file_exists(path)) {
            std::printf("\n    (modelo de amostra ausente: %s)", m);
            continue;
        }
        Scene3DRig rig(512, 288);
        ModelImport mi;
        mi.path = path;
        std::string detail;
        const Result<u64> r = rig.e.import_model(mi, nullptr, &detail);
        AUREA_CHECK_MSG(r.ok(), m);
        if (!r.ok()) continue;
        const Image8 img = rig.capture(512);
        const f32 cov = coverage(img);
        // Enquadrado: aparece (nem sumido, nem estourando o quadro inteiro).
        AUREA_CHECK_MSG(cov > 0.03f && cov < 0.95f, m);
        std::string out = std::string("scene3d_") + m;
        for (char& ch : out) if (ch == '/' || ch == '.') ch = '_';
        (void)write_png(out + ".png", img);
    }
}

// Bug do dono: foto/vídeo no projeto e DEPOIS um modelo 3D → o modelo não
// aparecia. O modelo importado por cima de uma mídia 2D tem de desenhar.
AUREA_TEST(Gpu, Scene3DModelImportedAfterPhotoIsVisible) {
    AUREA_REQUIRE_GPU();
    const std::string path = gltf_data("Box.glb");
    if (!file_exists(path)) { std::printf("\n    (modelo de amostra ausente: Box.glb)"); return; }
    Scene3DRig rig(256, 144);
    std::vector<u8> photo(256u * 144u * 4u);
    for (usize i = 0; i < photo.size(); i += 4) { photo[i] = 40; photo[i + 1] = 90; photo[i + 2] = 160; photo[i + 3] = 255; }
    AUREA_CHECK(rig.e.import_image(photo.data(), 256, 144, "foto", nullptr).ok());
    const Image8 before = rig.capture(256);
    ModelImport mi;
    mi.path = path;
    const Result<u64> id = rig.e.import_model(mi);
    AUREA_CHECK(id.ok());
    if (!id.ok()) return;
    const Image8 after = rig.capture(256);
    AUREA_CHECK_EQ(after.width, before.width);
    u32 changed = 0;
    for (u32 y = 0; y < after.height; ++y) {
        for (u32 x = 0; x < after.width; ++x) {
            const u8* a = after.at(x, y);
            const u8* b = before.at(x, y);
            if (std::abs(int(a[0]) - int(b[0])) + std::abs(int(a[1]) - int(b[1])) + std::abs(int(a[2]) - int(b[2])) > 24) ++changed;
        }
    }
    const f32 frac = static_cast<f32>(changed) / static_cast<f32>(after.width * after.height);
    std::printf("\n    modelo sobre a foto: %.3f do quadro", frac);
    AUREA_CHECK(frac > 0.03f && frac < 0.95f);
}


// Look-dev 3D (antes/depois): cenas em 1280x720 com a HDRI de estúdio, para
// comparar AA, cor, reflexos e sombras e medir o custo por quadro. PNGs em
// AUREA_LOOKDEV_DIR/<AUREA_LOOKDEV_TAG>_<cena>.png (sem a variável, só mede).
AUREA_TEST(Gpu, Scene3DLookDevRendersAndTimesPremiumScenes) {
    AUREA_REQUIRE_GPU();
    const char* dir = std::getenv("AUREA_LOOKDEV_DIR");
    const char* tagEnv = std::getenv("AUREA_LOOKDEV_TAG");
    const std::string tag = tagEnv && *tagEnv ? tagEnv : "atual";
    const char* hdriEnv = std::getenv("AUREA_LOOKDEV_HDRI");
    const std::string hdri = hdriEnv && *hdriEnv ? std::string(hdriEnv)
        : std::string(AUREA_TEST_DATA_DIR) + "/../../../output/iphone-cinematic-20s/assets/studio-original.hdr";
    // Rotação (graus) e escala da camada: ângulo 3/4 de catálogo, igual em todo "antes/depois".
    struct Shot { const char* name; const char* model; Vec3 rot; f32 scale; };
    // "@x.glb" = AUREA_LOOKDEV_ASSETS/x.glb (carros Khronos CC-BY, fora do git).
    const Shot shots[] = {{"capacete", "DamagedHelmet.glb", {0, 25, 0}, 1.4f},
                          {"esferas", "MetalRoughSpheres.glb", {0, 0, 0}, 1.4f},
                          {"alfa", "AlphaBlendModeTest.glb", {10, 20, 0}, 1.3f},
                          {"carro", "@CarConcept.glb", {14, 36, 0}, 1.0f},
                          {"carrinho", "@ToyCar.glb", {14, 32, 0}, 1.3f}};
    const char* assets = std::getenv("AUREA_LOOKDEV_ASSETS");
    for (const Shot& s : shots) {
        if (s.model[0] == '@' && !(assets && *assets)) continue;
        const std::string path = s.model[0] == '@' ? std::string(assets) + "/" + (s.model + 1) : gltf_data(s.model);
        if (!file_exists(path)) continue;
        Scene3DRig rig(1280, 720);
        ModelImport mi;
        mi.path = path;
        const Result<u64> model = rig.e.import_model(mi);
        AUREA_CHECK_MSG(model.ok(), s.name);
        if (!model.ok()) continue;
        if (Composition* c = rig.e.project()->timeline().composition(rig.e.project()->timeline().current())) {
            if (Layer* l = c->layer(LayerId::unpack(*model))) {
                l->transform.rotation = s.rot;
                l->transform.scale = Vec3{l->transform.scale.x * s.scale, l->transform.scale.y * s.scale, l->transform.scale.z * s.scale};
            }
        }
        if (file_exists(hdri)) AUREA_CHECK(rig.e.import_hdri(hdri.c_str()).ok());
        // AUREA_LOOKDEV_BG=1: mostra o HDRI como fundo (desligado por padrão no
        // projeto — o fundo preto do "antes" não é defeito, é o padrão).
        if (const char* bgEnv = std::getenv("AUREA_LOOKDEV_BG"); bgEnv && *bgEnv == '1' && file_exists(hdri)) {
            AUREA_CHECK(rig.e.set_environment_background(true));
        }
        // Variantes do pós para o "antes/depois" do AA e do HDR:
        // AUREA_LOOKDEV_QUALITY=0..4 (AUTO..ULTRA), AUREA_LOOKDEV_BLOOM=0/1,
        // AUREA_LOOKDEV_TONEMAP=0 (PBR Neutral)/1 (AgX), AUREA_LOOKDEV_AA=0 (sem AA).
        if (const char* q = std::getenv("AUREA_LOOKDEV_QUALITY"); q && *q) {
            AUREA_CHECK(rig.e.set_scene3d_quality(static_cast<u32>(std::atoi(q))));
        }
        if (const char* b = std::getenv("AUREA_LOOKDEV_BLOOM"); b && *b) AUREA_CHECK(rig.e.set_scene3d_bloom(*b == '1', 0.6f, 0.0f));
        if (const char* t = std::getenv("AUREA_LOOKDEV_TONEMAP"); t && *t) {
            AUREA_CHECK(rig.e.set_scene3d_tonemap(static_cast<u32>(std::atoi(t)), 1.0f));
        }
        if (const char* aa = std::getenv("AUREA_LOOKDEV_AA"); aa && *aa == '0') rig.e.renderer().scene_renderer().set_antialias(false);
        // AUREA_LOOKDEV_STUDIO=<preset> (estudio_escuro | estudio_produto | ceu_sol):
        // estúdio procedural como ambiente e fundo + o chão do grupo (modo 1;
        // AUREA_LOOKDEV_FLOOR=0..2 troca o modo). O modelo fica reto (sem a
        // inclinação em X do "3/4 de catálogo"): o chão é horizontal.
        if (const char* st = std::getenv("AUREA_LOOKDEV_STUDIO"); st && *st) {
            const u32 preset = scene3d::studio_preset_from_name(st);
            AUREA_CHECK_MSG(preset != 0, st);
            if (Composition* c = rig.e.project()->timeline().composition(rig.e.project()->timeline().current())) {
                if (Layer* l = c->layer(LayerId::unpack(*model))) l->transform.rotation.x = 0.0f;
            }
            AUREA_CHECK(rig.e.set_studio_environment(preset).ok());
            AUREA_CHECK(rig.e.set_environment_background(true));
            u32 floorMode = 1;
            if (const char* fm = std::getenv("AUREA_LOOKDEV_FLOOR"); fm && *fm) floorMode = static_cast<u32>(std::atoi(fm));
            if (preset == 1) AUREA_CHECK(rig.e.set_scene_floor(floorMode, 0.012f, 0.012f, 0.014f, 0.12f, 1.0f, 0.9f, 6.0f));
            else if (preset == 2) AUREA_CHECK(rig.e.set_scene_floor(floorMode, 0.2f, 0.2f, 0.21f, 0.45f, 0.3f, 0.85f, 8.0f));
            else AUREA_CHECK(rig.e.set_scene_floor(floorMode, 0.30f, 0.28f, 0.25f, 0.7f, 0.1f, 0.8f, 10.0f));
        }
        (void)rig.capture(1280);   // aquece pipelines e o IBL
        f64 best = 1e9;
        Image8 img;
        for (int i = 0; i < 3; ++i) {
            const auto t0 = std::chrono::steady_clock::now();
            img = rig.capture(1280);
            best = std::min(best, std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - t0).count());
        }
        AUREA_CHECK_MSG(coverage(img) > 0.03f, s.name);
        std::printf("\n    lookdev %s/%s: %ux%u, melhor quadro %.1f ms", tag.c_str(), s.name, img.width, img.height, best);
        if (dir && *dir) (void)write_png(std::string(dir) + "/" + tag + "_" + s.name + ".png", img);
    }
}

// -----------------------------------------------------------------------------
// AA e HDR do 3D: MSAA no passe da cena (resolve no tile), recorte MASK por
// cobertura, bloom HDR e tone map no pós do grupo.
// -----------------------------------------------------------------------------
namespace {

std::string gltf_b64(const std::vector<u8>& bin) {
    static const char* b64 = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string enc;
    for (usize i = 0; i < bin.size(); i += 3) {
        const u32 v = (static_cast<u32>(bin[i]) << 16) | (i + 1 < bin.size() ? static_cast<u32>(bin[i + 1]) << 8 : 0u)
                    | (i + 2 < bin.size() ? bin[i + 2] : 0u);
        enc += b64[(v >> 18) & 63];
        enc += b64[(v >> 12) & 63];
        enc += i + 1 < bin.size() ? b64[(v >> 6) & 63] : '=';
        enc += i + 2 < bin.size() ? b64[v & 63] : '=';
    }
    return enc;
}

/// Quadrado (2 triângulos) virado para o observador, com COR_0 de alfa em
/// degradê da esquerda (0) para a direita (1). `mask`: MASK com corte 0,5 (a
/// borda do recorte é uma reta no meio do quadrado, longe das arestas);
/// senão, emissivo `emissive` sobre base preta (cor plana em HDR).
std::string write_quad_gltf(const char* name, bool mask, f32 emissive) {
    const f32 pos[12] = {-0.5f, -0.5f, 0.0f, 0.5f, -0.5f, 0.0f, 0.5f, 0.5f, 0.0f, -0.5f, 0.5f, 0.0f};
    const f32 col[16] = {1, 1, 1, 0, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 0};
    const u16 idx[6] = {0, 1, 2, 0, 2, 3};
    std::vector<u8> bin(48 + 64 + 12);
    std::memcpy(bin.data(), pos, 48);
    std::memcpy(bin.data() + 48, col, 64);
    std::memcpy(bin.data() + 112, idx, 12);
    const std::string material = mask
        ? R"({"pbrMetallicRoughness":{"baseColorFactor":[1,1,1,1],"metallicFactor":0,"roughnessFactor":1},"alphaMode":"MASK","alphaCutoff":0.5,"extensions":{"KHR_materials_unlit":{}}})"
        : std::string(R"({"pbrMetallicRoughness":{"baseColorFactor":[0,0,0,1],"metallicFactor":0,"roughnessFactor":1},"emissiveFactor":[1,1,1],"extensions":{"KHR_materials_emissive_strength":{"emissiveStrength":)")
          + std::to_string(emissive) + "}}}";
    std::string json = R"({"asset":{"version":"2.0"},"scene":0,"scenes":[{"nodes":[0]}],"nodes":[{"mesh":0}],)";
    json += R"("meshes":[{"primitives":[{"attributes":{"POSITION":0)";
    json += mask ? R"(,"COLOR_0":1)" : "";
    json += R"(},"indices":2,"material":0}]}],"materials":[)" + material + "],";
    json += R"("extensionsUsed":["KHR_materials_unlit","KHR_materials_emissive_strength"],)";
    json += R"("buffers":[{"byteLength":124,"uri":"data:application/octet-stream;base64,)" + gltf_b64(bin) + R"("}],)";
    json += R"("bufferViews":[{"buffer":0,"byteOffset":0,"byteLength":48},{"buffer":0,"byteOffset":48,"byteLength":64},{"buffer":0,"byteOffset":112,"byteLength":12}],)";
    json += R"("accessors":[{"bufferView":0,"componentType":5126,"count":4,"type":"VEC3","min":[-0.5,-0.5,0],"max":[0.5,0.5,0]},)";
    json += R"({"bufferView":1,"componentType":5126,"count":4,"type":"VEC4"},{"bufferView":2,"componentType":5123,"count":6,"type":"SCALAR"}]})";
    const std::string path = std::string("aurea_teste_") + name + ".gltf";
    std::FILE* f = std::fopen(path.c_str(), "wb");
    std::fwrite(json.data(), 1, json.size(), f);
    std::fclose(f);
    return path;
}

/// Pixels "de borda": nem fundo nem o objeto cheio (canal vermelho entre 12 e
/// 243), dentro da janela [x0,x1)×[y0,y1).
u32 edge_pixels(const Image8& img, u32 x0, u32 y0, u32 x1, u32 y1) {
    u32 n = 0;
    for (u32 y = y0; y < y1 && y < img.height; ++y) {
        for (u32 x = x0; x < x1 && x < img.width; ++x) {
            const u8 r = img.at(x, y)[0];
            n += r > 12 && r < 243;
        }
    }
    return n;
}

/// Níveis distintos de cinza nos pixels de borda (4× MSAA dá ≥ 3 degraus).
u32 edge_levels(const Image8& img) {
    bool seen[256]{};
    u32 n = 0;
    for (u32 y = 0; y < img.height; ++y) {
        for (u32 x = 0; x < img.width; ++x) {
            const u8 r = img.at(x, y)[0];
            if (r > 12 && r < 243 && !seen[r]) { seen[r] = true; ++n; }
        }
    }
    return n;
}

void rotate_layer(Engine& e, u64 id, Vec3 rot, f32 scale = 1.0f) {
    if (Composition* c = e.project()->timeline().composition(e.project()->timeline().current())) {
        if (Layer* l = c->layer(LayerId::unpack(id))) {
            l->transform.rotation = rot;
            l->transform.scale = l->transform.scale * scale;
        }
    }
}

} // namespace

AUREA_TEST(Gpu, Scene3DMsaaSmoothsGeometricEdges) {
    AUREA_REQUIRE_GPU();
    Scene3DRig rig(320, 180);
    ModelImport mi;
    mi.path = write_triangle_gltf(true, 1.0f, 1.0f, 1.0f);   // branco unlit sobre preto: contraste máximo
    const Result<u64> id = rig.e.import_model(mi);
    AUREA_CHECK(id.ok());
    if (!id.ok()) return;
    rotate_layer(rig.e, *id, Vec3{0, 0, 7});                  // nenhuma aresta alinhada ao pixel
    const u32 samples = rig.e.renderer().scene_renderer().pass_samples();
    rig.e.renderer().scene_renderer().set_antialias(false);
    const Image8 hard = rig.capture(320);
    rig.e.renderer().scene_renderer().set_antialias(true);
    const Image8 msaa = rig.capture(320);
    AUREA_CHECK(rig.e.set_scene3d_quality(static_cast<u32>(Scene3DQuality::Low)));
    const Image8 fxaa = rig.capture(320);
    const u32 n1 = edge_pixels(hard, 0, 0, 320, 180), n4 = edge_pixels(msaa, 0, 0, 320, 180);
    const u32 nf = edge_pixels(fxaa, 0, 0, 320, 180);
    std::printf("    aresta branco/preto: sem AA %u px de borda (%u niveis), MSAA %ux %u px (%u niveis), FXAA %u px\n",
                n1, edge_levels(hard), rig.e.renderer().scene_renderer().pass_samples() > 0 ? samples : 0u, n4,
                edge_levels(msaa), nf);
    (void)write_png("scene3d_aa_sem.png", hard);
    (void)write_png("scene3d_aa_msaa.png", msaa);
    (void)write_png("scene3d_aa_fxaa.png", fxaa);
    if (samples < 4) {
        std::printf("    (aparelho sem MSAA 4x: so o FXAA e medido)\n");
    } else {
        // Sem AA a aresta é escada: nenhum pixel parcial. Com 4× cada pixel
        // cortado pela aresta vira degradê — centenas ao longo do perímetro.
        AUREA_CHECK(n1 <= 4);
        AUREA_CHECK(n4 >= 150);
        AUREA_CHECK(n4 >= 20 * std::max(n1, 1u));
        AUREA_CHECK(edge_levels(msaa) >= 3);
    }
    AUREA_CHECK(nf >= 100);   // o nível BAIXO (FXAA) também suaviza
}

AUREA_TEST(Gpu, Scene3DMaskCutoutIsAntialiasedByCoverage) {
    AUREA_REQUIRE_GPU();
    Scene3DRig rig(320, 180);
    ModelImport mi;
    mi.path = write_quad_gltf("recorte", true, 0.0f);
    const Result<u64> id = rig.e.import_model(mi);
    AUREA_CHECK(id.ok());
    if (!id.ok()) return;
    rotate_layer(rig.e, *id, Vec3{0, 0, 9});
    const bool coverage = rig.e.gpu()->capabilities().alphaToOne && rig.e.renderer().scene_renderer().pass_samples() > 1;
    rig.e.renderer().scene_renderer().set_antialias(false);
    const Image8 hard = rig.capture(320);
    rig.e.renderer().scene_renderer().set_antialias(true);
    const Image8 soft = rig.capture(320);
    (void)write_png("scene3d_mask_sem.png", hard);
    (void)write_png("scene3d_mask_msaa.png", soft);
    // Caixa do que aparece (a metade direita do quadrado): a coluna da
    // esquerda dela é o recorte (reta no meio do quadrado, longe das arestas
    // de cima e de baixo). A janela de medida fica em volta dele.
    u32 x0 = 320, y0 = 180, x1 = 0, y1 = 0;
    for (u32 y = 0; y < 180; ++y) for (u32 x = 0; x < 320; ++x) {
        if (hard.at(x, y)[0] > 128) { x0 = std::min(x0, x); y0 = std::min(y0, y); x1 = std::max(x1, x); y1 = std::max(y1, y); }
    }
    AUREA_CHECK(x1 > x0 + 20 && y1 > y0 + 40);
    if (!(x1 > x0 + 20 && y1 > y0 + 40)) return;
    const u32 cy = (y0 + y1) / 2, band = (y1 - y0) / 4;
    u32 cut = x1;
    for (u32 x = 0; x < 320; ++x) if (hard.at(x, cy)[0] > 128) { cut = x; break; }
    const u32 nh = edge_pixels(hard, cut > 12 ? cut - 12 : 0, cy - band, cut + 12, cy + band);
    const u32 ns = edge_pixels(soft, cut > 12 ? cut - 12 : 0, cy - band, cut + 12, cy + band);
    const u8 left = soft.at(cut > 10 ? cut - 10 : 0, cy)[0];
    const u8 right = soft.at((cut + x1) / 2, cy)[0];
    std::printf("    recorte MASK (cobertura %s): caixa %u..%u x %u..%u, corte em x=%u; sem AA %u px de borda, com MSAA %u px; "
                "esquerda %u, direita %u\n", coverage ? "sim" : "nao", x0, x1, y0, y1, cut, nh, ns, left, right);
    AUREA_CHECK(left < 20 && right > 235);
    if (coverage) {
        AUREA_CHECK(nh <= 3);
        AUREA_CHECK(ns >= band);   // ~um pixel parcial por linha ao longo do recorte
    }
}

AUREA_TEST(Gpu, Scene3DHdrEmissiveBloomsAndOutputStaysInRange) {
    AUREA_REQUIRE_GPU();
    Scene3DRig rig(320, 180);
    ModelImport mi;
    mi.path = write_quad_gltf("emissivo", false, 8.0f);   // emissivo 8× o branco: HDR de verdade
    const Result<u64> id = rig.e.import_model(mi);
    AUREA_CHECK(id.ok());
    if (!id.ok()) return;
    rotate_layer(rig.e, *id, Vec3{0, 0, 0}, 0.6f);
    TextureDesc d;
    d.width = 320;
    d.height = 180;
    d.format = SurfaceFormat::RGBA16F;
    d.renderTarget = true;
    d.transferSrc = true;
    const TextureHandle target = *rig.e.gpu()->create_texture(d);
    std::vector<u16> half(320 * 180 * 4);
    auto render = [&](std::vector<f32>& out) {
        AUREA_CHECK(rig.e.render_offscreen(target, 320, 180).ok());
        AUREA_CHECK(rig.e.gpu()->read_texture(target, half.data(), 320 * 8).ok());
        out.resize(half.size());
        for (usize i = 0; i < half.size(); ++i) out[i] = half_to_float(half[i]);
    };
    std::vector<f32> off, on;
    AUREA_CHECK(rig.e.set_scene3d_bloom(false, 0.6f, 0.0f));
    render(off);
    AUREA_CHECK(rig.e.set_scene3d_bloom(true, 0.6f, 1.25f));   // o padrão
    render(on);
    // Caixa do quadrado (sem bloom) e três faixas: dentro, halo (4..14 px
    // fora da borda) e longe (canto da imagem).
    u32 x0 = 320, y0 = 180, x1 = 0, y1 = 0;
    for (u32 y = 0; y < 180; ++y) for (u32 x = 0; x < 320; ++x) {
        if (off[(y * 320 + x) * 4] > 0.5f) { x0 = std::min(x0, x); y0 = std::min(y0, y); x1 = std::max(x1, x); y1 = std::max(y1, y); }
    }
    AUREA_CHECK(x1 > x0 && y1 > y0);
    if (!(x1 > x0 && y1 > y0)) { rig.e.gpu()->destroy_texture(target); return; }
    bool finite = true, inRange = true;
    f64 haloOn = 0, haloOff = 0;
    u32 haloN = 0;
    for (u32 y = 0; y < 180; ++y) for (u32 x = 0; x < 320; ++x) {
        const usize i = (y * 320 + x) * 4;
        for (u32 c = 0; c < 4; ++c) {
            finite = finite && std::isfinite(on[i + c]) && std::isfinite(off[i + c]);
            inRange = inRange && on[i + c] >= 0.0f && on[i + c] <= 1.0005f;
        }
        const i32 dx = std::max(std::max(static_cast<i32>(x0) - static_cast<i32>(x), static_cast<i32>(x) - static_cast<i32>(x1)), 0);
        const i32 dy = std::max(std::max(static_cast<i32>(y0) - static_cast<i32>(y), static_cast<i32>(y) - static_cast<i32>(y1)), 0);
        const i32 dist = std::max(dx, dy);
        if (dist >= 4 && dist <= 14) { haloOn += on[i]; haloOff += off[i]; ++haloN; }
    }
    const usize centre = ((y0 + y1) / 2 * 320 + (x0 + x1) / 2) * 4;
    const f32 far = on[(2 * 320 + 2) * 4];
    std::printf("    emissivo 8x: centro %.3f (sem bloom %.3f); halo medio %.4f (sem bloom %.4f); canto %.5f\n",
                static_cast<double>(on[centre]), static_cast<double>(off[centre]), haloOn / std::max(haloN, 1u),
                haloOff / std::max(haloN, 1u), static_cast<double>(far));
    AUREA_CHECK(finite);
    AUREA_CHECK(inRange);
    // O tone map leva 8 para perto de 1 sem estourar; o bloom espalha a luz
    // que passa de 1 para fora do objeto (o fundo preto ganha halo).
    AUREA_CHECK(off[centre] > 0.9f && off[centre] <= 1.0f);
    AUREA_CHECK(haloOff / std::max(haloN, 1u) < 0.002);
    AUREA_CHECK(haloOn / std::max(haloN, 1u) > 0.004);
    AUREA_CHECK(far < 0.02f);
    rig.e.gpu()->destroy_texture(target);
}

// Chão do grupo 3D (v32): o reflexo planar mostra o objeto espelhado logo
// abaixo dele; o shadow catcher é transparente longe do objeto (o fundo 2D
// passa intacto) e escurece embaixo dele; as escolhas voltam do arquivo.
AUREA_TEST(Gpu, Scene3DFloorReflectsAndCatchesShadows) {
    AUREA_REQUIRE_GPU();
    const std::string path = gltf_data("Box.glb");
    if (!file_exists(path)) return;
    Scene3DRig rig(384, 216);
    ModelImport mi;
    mi.path = path;
    const Result<u64> model = rig.e.import_model(mi);
    AUREA_CHECK(model.ok());
    if (!model.ok()) return;
    Composition* comp = rig.e.project()->timeline().composition(rig.e.project()->timeline().current());
    AUREA_CHECK(comp != nullptr);
    if (!comp) return;
    comp->set_background(Color{0, 0, 0, 1});
    if (Layer* l = comp->layer(LayerId::unpack(*model))) {
        l->transform.rotation = Vec3{0, 30, 0};
        l->transform.scale = l->transform.scale * 0.5f;
    }
    AUREA_CHECK(rig.e.set_studio_environment(1).ok());
    AUREA_CHECK(rig.e.studio_environment() == 1u);
    auto luma = [](const Image8& img, u32 x, u32 y) {
        const u8* p = img.at(x, y);
        return static_cast<f32>(std::max(p[0], std::max(p[1], p[2])));   // a caixa é vermelha
    };
    // Sem chão: a caixa do objeto na tela.
    AUREA_CHECK(rig.e.set_scene_floor(0, 0, 0, 0, 0.02f, 1.0f, 0.0f));
    const Image8 bare = rig.capture(384);
    u32 x0 = bare.width, x1 = 0, y0 = bare.height, y1 = 0;
    for (u32 y = 0; y < bare.height; ++y) {
        for (u32 x = 0; x < bare.width; ++x) {
            if (luma(bare, x, y) > 10.0f) { x0 = std::min(x0, x); x1 = std::max(x1, x); y0 = std::min(y0, y); y1 = std::max(y1, y); }
        }
    }
    AUREA_CHECK(x1 > x0 && y1 > y0 && y1 + 12 < bare.height);
    if (!(x1 > x0 && y1 > y0 && y1 + 12 < bare.height)) return;
    const u32 w = x1 - x0, rowA = y1 + 3, rowB = std::min(bare.height - 1, y1 + 3 + (y1 - y0) / 4);
    auto mean = [&](const Image8& img, u32 ax, u32 bx) {
        f64 s = 0; u32 n = 0;
        for (u32 y = rowA; y <= rowB; ++y) for (u32 x = ax; x < bx; ++x) { s += luma(img, x, y); ++n; }
        return n ? s / n : 0.0;
    };
    // Chão preto espelhado: com reflexo × sem reflexo.
    AUREA_CHECK(rig.e.set_scene_floor(1, 0, 0, 0, 0.02f, 1.0f, 0.0f));
    const Image8 mirror = rig.capture(384);
    AUREA_CHECK(rig.e.set_scene_floor(1, 0, 0, 0, 0.02f, 0.0f, 0.0f));
    const Image8 matte = rig.capture(384);
    const u32 ix0 = x0 + w / 4, ix1 = x1 - w / 4;
    const u32 ox1 = x0 > w / 3 ? x0 - w / 3 : 0;
    const f64 below = mean(mirror, ix0, ix1) - mean(matte, ix0, ix1);
    const f64 beside = ox1 > 4 ? mean(mirror, 0, ox1) : 0.0;
    std::printf("\n    chao: reflexo embaixo +%.1f, chao ao lado %.1f", below, beside);
    AUREA_CHECK(below > 8.0);
    AUREA_CHECK(mean(mirror, ix0, ix1) > beside + 6.0);
    (void)write_png("scene3d_chao_reflexo.png", mirror);

    // Shadow catcher sobre fundo 2D branco: longe do objeto o branco passa intacto.
    comp->set_background(Color{1, 1, 1, 1});
    AUREA_CHECK(rig.e.set_scene_floor(2, 0.5f, 0.5f, 0.5f, 0.3f, 0.0f, 1.0f));
    const Image8 catcher = rig.capture(384);
    (void)write_png("scene3d_chao_catcher.png", catcher);
    const f32 corner = std::min(luma(catcher, 2, catcher.height - 3), luma(catcher, catcher.width - 3, catcher.height - 3));
    // O mais escuro na faixa do pé do objeto (o objeto é vermelho: o canal
    // máximo dele é alto; a sombra é cinza/preta).
    const f64 under = [&] {
        f32 m = 255.0f;
        const u32 xa = x0 > w / 2 ? x0 - w / 2 : 0, xb = std::min(catcher.width, x1 + w / 2);
        for (u32 y = y1 > 2 ? y1 - 2 : 0; y < std::min(catcher.height, y1 + 8); ++y)
            for (u32 x = xa; x < xb; ++x) m = std::min(m, luma(catcher, x, y));
        return static_cast<f64>(m);
    }();
    std::printf("\n    shadow catcher: canto %.1f, embaixo %.1f", corner, under);
    AUREA_CHECK(corner > 250.0f);
    AUREA_CHECK(under < 200.0);

    // Volta do arquivo.
    const char* file = "aurea_teste_chao.aurea";
    AUREA_CHECK(rig.e.save_project(file).ok());
    AUREA_CHECK(rig.e.set_scene_floor(0, 1, 1, 1, 1, 0, 0));
    AUREA_CHECK(rig.e.load_project(file).ok());
    f32 fl[8]{};
    AUREA_CHECK(rig.e.query_scene_floor(fl));
    AUREA_CHECK(fl[0] == 2.0f && std::fabs(fl[1] - 0.5f) < 1e-6f && std::fabs(fl[4] - 0.3f) < 1e-6f && fl[6] == 1.0f);
    AUREA_CHECK(rig.e.studio_environment() == 1u);
    std::remove(file);
}

AUREA_TEST(Gpu, Scene3DSkinnedModelAnimatesOnTheTimelineClock) {
    AUREA_REQUIRE_GPU();
    const std::string path = gltf_data("Fox.glb");
    if (!file_exists(path)) return;
    Scene3DRig rig(384, 216);
    ModelImport mi;
    mi.path = path;
    AUREA_CHECK(rig.e.import_model(mi).ok());
    auto seek = [&](i64 frame) {
        Command c;
        c.type = CommandType::PlaybackSeek;
        c.seek.time = TickNs{frame * 1'000'000'000LL / 30};
        AUREA_CHECK(rig.e.apply_command(c).ok());
    };
    seek(0);
    const Image8 a = rig.capture(384);
    seek(12);
    const Image8 b = rig.capture(384);
    seek(0);
    const Image8 a2 = rig.capture(384);
    AUREA_CHECK(coverage(a) > 0.02f && coverage(b) > 0.02f);
    // A pose mudou entre 0 e 0,4 s (a raposa anda), e voltar ao 0 dá o mesmo quadro.
    u64 diff = 0, back = 0;
    for (usize i = 0; i < a.rgba.size() && i < b.rgba.size(); ++i) {
        diff += static_cast<u64>(std::abs(a.rgba[i] - b.rgba[i]) > 24);
        back = std::max<u64>(back, static_cast<u64>(std::abs(a.rgba[i] - a2.rgba[i])));
    }
    std::printf("    pixels que mudaram entre 0 e 0,4 s: %llu\n", static_cast<unsigned long long>(diff));
    AUREA_CHECK(diff > 500);
    AUREA_CHECK(back <= 2);
    (void)write_png("scene3d_fox_t0.png", a);
    (void)write_png("scene3d_fox_t12.png", b);
}

/// Legacy text recipes must remain still until the user authors layer keys.
AUREA_TEST(Gpu, Text3DOnlyMovesWithUserKeyframes) {
    AUREA_REQUIRE_GPU();
    auto seek = [](Scene3DRig& rig, i64 frame) {
        Command c;
        c.type = CommandType::PlaybackSeek;
        c.seek.time = TickNs{frame * 1'000'000'000LL / 30};
        AUREA_CHECK(rig.e.apply_command(c).ok());
    };
    auto diff_de = [](const Image8& a, const Image8& b) {
        u64 n = 0;
        for (usize i = 0; i < a.rgba.size() && i < b.rgba.size(); ++i) {
            n += static_cast<u64>(std::abs(a.rgba[i] - b.rgba[i]) > 24);
        }
        return n;
    };

    // Mesma montagem do `Text3DRendersEditsUndoesAndSurvivesReopen`, que já
    // passa: 320x180, "AUREA", laranja. Aqui só entra a variável TEMPO.
    auto laranja = [](const Image8& img) {
        u32 n = 0;
        u8 pico = 0;
        for (usize i = 0; i < img.rgba.size(); i += 4) {
            pico = std::max(pico, img.rgba[i]);
            if (img.rgba[i] > 90 && img.rgba[i] > img.rgba[i + 1] + 30 && img.rgba[i + 1] > img.rgba[i + 2] + 10) ++n;
        }
        return std::pair<u32, u8>{n, pico};
    };

    for (u32 mode = 0; mode <= 4; ++mode) {
        Scene3DRig rig(320, 180);
        scene3d::Text3DSpec spec;
        spec.content = "AUREA";
        spec.color = Vec4{1.0f, .45f, 0.0f, 1.0f};
        spec.animation = mode;
        spec.animationDuration = .5f;   // onda inteira em 0,5 s: o pico cai no quadro 4
        spec.animationStagger = 0.f;
        spec.animationAmount = .3f;
        const Result<u64> id = rig.e.add_text3d(spec);
        AUREA_CHECK(id.ok());
        if (!id.ok()) continue;

        seek(rig, 0);
        const Image8 a = rig.capture(320);
        seek(rig, 4);
        const Image8 b = rig.capture(320);
        seek(rig, 0);
        const Image8 a2 = rig.capture(320);

        const auto [na, pico] = laranja(a);
        const u64 mudou = diff_de(a, b);
        const u64 voltou = diff_de(a, a2);
        std::printf("    modo %u: laranja=%u pico=%u  mudaram=%llu  voltou=%llu\n", mode, na,
                    static_cast<unsigned>(pico), static_cast<unsigned long long>(mudou),
                    static_cast<unsigned long long>(voltou));
        AUREA_CHECK_MSG(na > 200, "texto tem de aparecer");
        AUREA_CHECK_MSG(mudou == 0, "texto 3D nao deve animar sozinho");
        // Voltar ao quadro 0 tem de devolver exatamente o mesmo quadro.
        AUREA_CHECK(voltou <= 2);
        auto* project = rig.e.project();
        auto* comp = project->timeline().composition(project->timeline().current());
        auto* layer = comp->layer(LayerId::unpack(*id));
        AUREA_CHECK_EQ(layer->model.animationClip, -1);
        auto& x = layer->tracks.get_or_create(TrackProperty::PositionX);
        (void)x.set(FrameIndex{0}, layer->transform.position.x);
        (void)x.set(FrameIndex{4}, layer->transform.position.x + 45);
        auto& y = layer->tracks.get_or_create(TrackProperty::RotationY);
        (void)y.set(FrameIndex{0}, 0);
        (void)y.set(FrameIndex{4}, 35);
        seek(rig, 4);
        AUREA_CHECK_MSG(diff_de(a, rig.capture(320)) > 200, "keyframes manuais devem mover texto 3D");

    }
}

AUREA_TEST(Gpu, Scene3DMorphTargetsFollowTheAnimation) {
    AUREA_REQUIRE_GPU();
    const std::string path = gltf_data("AnimatedMorphCube.glb");
    if (!file_exists(path)) return;
    Scene3DRig rig(384, 216);
    ModelImport mi;
    mi.path = path;
    AUREA_CHECK(rig.e.import_model(mi).ok());
    auto seek = [&](i64 frame) {
        Command c;
        c.type = CommandType::PlaybackSeek;
        c.seek.time = TickNs{frame * 1'000'000'000LL / 30};
        AUREA_CHECK(rig.e.apply_command(c).ok());
    };
    seek(0);
    const Image8 a = rig.capture(384);
    seek(30);
    const Image8 b = rig.capture(384);
    u64 diff = 0;
    for (usize i = 0; i < a.rgba.size() && i < b.rgba.size(); ++i) diff += static_cast<u64>(std::abs(a.rgba[i] - b.rgba[i]) > 24);
    AUREA_CHECK(coverage(a) > 0.02f && coverage(b) > 0.02f);
    AUREA_CHECK(diff > 300);
    (void)write_png("scene3d_morph_t0.png", a);
    (void)write_png("scene3d_morph_t30.png", b);
}

AUREA_TEST(Gpu, Scene3DKeyLightCastsShadows) {
    AUREA_REQUIRE_GPU();
    const std::string path = gltf_data("MetalRoughSpheres.glb");
    if (!file_exists(path)) return;
    Scene3DRig rig(512, 288);
    ModelImport mi;
    mi.path = path;
    auto id = rig.e.import_model(mi);
    AUREA_CHECK(id.ok());
    if (!id.ok()) return;
    // O estúdio padrão ficou mais claro (357615535, 1.1.4) e enche a sombra: meia luz mede a luz principal.
    AUREA_CHECK(rig.e.set_environment_params(0.5f, 0.0f));
    const Image8 lit = rig.capture(512);
    // Sem projetar sombra: a mesma cena, só o passe de sombra desligado.
    Composition* comp = rig.e.project()->timeline().composition(rig.e.project()->timeline().current());
    comp->layer(LayerId::unpack(*id))->model.castShadows = false;
    rig.e.request_render();
    const Image8 noShadow = rig.capture(512);
    f64 sumLit = 0, sumNo = 0;
    u64 darker = 0, energy = 0;
    for (usize i = 0; i + 3 < lit.rgba.size() && i + 3 < noShadow.rgba.size(); i += 4) {
        const int a = lit.rgba[i] + lit.rgba[i + 1] + lit.rgba[i + 2];
        const int b = noShadow.rgba[i] + noShadow.rgba[i + 1] + noShadow.rgba[i + 2];
        sumLit += a;
        sumNo += b;
        darker += static_cast<u64>(b - a > 12);   // ~4/255 por canal
        energy += static_cast<u64>(std::max(b - a, 0));
    }
    std::printf("    pixels escurecidos pela sombra: %llu, energia %llu (luz media %.1f -> %.1f)\n",
                static_cast<unsigned long long>(darker), static_cast<unsigned long long>(energy),
                sumNo / (lit.rgba.size() / 4), sumLit / (lit.rgba.size() / 4));
    // As esferas de trás recebem a sombra das da frente: há área mais escura,
    // e nada fica mais claro com a sombra ligada. Sombra suave (PCSS): a borda
    // abre e o pico cai — o antigo "> 30 em 182 px" contava borda dura. Medido
    // com PCSS: 557 px > 12 e energia 16196; o PCF antigo dava 394 px e 12621
    // (a sombra de agora escurece MAIS no total, só que espalhada). O IBL de
    // estúdio domina; a chave padrão é 1,2.
    AUREA_CHECK(darker > 300);
    AUREA_CHECK(energy > 9000);
    AUREA_CHECK(sumLit < sumNo);
    (void)write_png("scene3d_sombra_on.png", lit);
    (void)write_png("scene3d_sombra_off.png", noShadow);
}

/// Modelos reais do usuário (fora do git): AUREA_EXTRA_MODELS=<pasta>. Sem a
/// variável, o teste não faz nada.
AUREA_TEST(Gpu, Scene3DExtraModelsImportAndRender) {
    AUREA_REQUIRE_GPU();
    const char* dir = std::getenv("AUREA_EXTRA_MODELS");
    if (!dir || !*dir) return;
    const char* names[] = {"final astronaut motion.fbx", "FINAL_MODEL_23.fbx", "Minecraft2.fbx", "Torch.obj",
                           "anel_teste.obj", "cc8b74aeda164d6a8f58b0d5e5e40349.fbx.fbx", "Mineways2Skfb.obj"};
    for (const char* n : names) {
        const std::string path = std::string(dir) + "/" + n;
        if (!file_exists(path)) continue;
        Scene3DRig rig(384, 216);
        ModelImport mi;
        mi.path = path;
        std::string detail;
        const u64 t0 = monotonic_ns();
        const Result<u64> r = rig.e.import_model(mi, nullptr, &detail);
        const f64 ms = static_cast<f64>(monotonic_ns() - t0) / 1e6;
        std::printf("    %s: %s (%.0f ms) %s\n", n, r.ok() ? "ok" : "FALHOU", ms, detail.c_str());
        AUREA_CHECK_MSG(r.ok(), n);
        if (!r.ok()) continue;
        const Image8 img = rig.capture(384);
        std::printf("      cobertura %.3f\n", coverage(img));
        AUREA_CHECK_MSG(coverage(img) > 0.005f, n);
        std::string out = std::string("extra_") + n + ".png";
        for (char& ch : out) if (ch == ' ') ch = '_';
        (void)write_png(out, img);
    }
}

AUREA_TEST(Gpu, ImportedImageIsVisibleOnTheVeryFirstFrame) {
    AUREA_REQUIRE_GPU();
    Scene3DRig rig(128, 72);
    std::vector<u8> px(64 * 64 * 4);
    for (usize i = 0; i < px.size(); i += 4) { px[i] = 255; px[i + 1] = 0; px[i + 2] = 0; px[i + 3] = 255; }
    auto id = rig.e.import_image(px.data(), 64, 64, "vermelho");
    AUREA_CHECK(id.ok());
    // O primeiro quadro depois do import já mostra a imagem (nada de preto
    // até o próximo redesenho).
    const Image8 img = rig.capture(128);
    const u8* c = img.at(img.width / 2, img.height / 2);
    AUREA_CHECK_MSG(c[0] > 200 && c[1] < 40 && c[2] < 40, "imagem nova saiu preta no primeiro quadro");
}

AUREA_TEST(Gpu, ShapesRenderAsCrispVectorSdfs) {
    AUREA_REQUIRE_GPU();
    for (u32 preset = 0; preset < 15; ++preset) {
        Scene3DRig rig(256, 256);
        auto id = rig.e.add_shape(preset);
        AUREA_CHECK(id.ok());
        const Image8 img = rig.capture(256);
        const f32 cov = coverage(img);
        // Aparece e não estoura: toda forma ocupa uma parte do quadro.
        AUREA_CHECK_MSG(cov > 0.02f && cov < 0.5f, "forma sem pixels ou enchendo o quadro");
        char name[48];
        std::snprintf(name, sizeof(name), "forma_%02u.png", preset);
        (void)write_png(name, img);
        if (preset == 0) {
            // Círculo: centro branco, canto da caixa vazio (é um círculo, não um quadrado).
            const u8* c = img.at(128, 128);
            AUREA_CHECK(c[0] > 240 && c[1] > 240 && c[2] > 240);
            const u8* corner = img.at(128 - 36, 128 - 36);
            AUREA_CHECK(corner[0] < 20);
        }
    }
    // Contorno e cor: um anel vermelho de contorno azul.
    Scene3DRig rig(256, 256);
    auto id = rig.e.add_shape(10);   // quadrado
    Command f;
    f.type = CommandType::ShapeSetFill;
    f.text_color.layer = LayerId::unpack(*id);
    f.text_color.r = 1; f.text_color.g = 0; f.text_color.b = 0; f.text_color.a = 1;
    AUREA_CHECK(rig.e.apply_command(f).ok());
    Command st;
    st.type = CommandType::ShapeSetStroke;
    st.text_color.layer = LayerId::unpack(*id);
    st.text_color.r = 0; st.text_color.g = 0; st.text_color.b = 1; st.text_color.a = 1;
    AUREA_CHECK(rig.e.apply_command(st).ok());
    Command w;
    w.type = CommandType::ShapeSetParam;
    w.shape_param.layer = LayerId::unpack(*id);
    w.shape_param.param = 4;
    w.shape_param.value = 8.0f;
    AUREA_CHECK(rig.e.apply_command(w).ok());
    const Image8 img = rig.capture(256);
    const u8* center = img.at(128, 128);
    AUREA_CHECK(center[0] > 240 && center[2] < 20);                   // preenchimento vermelho
    // Borda da caixa (~38 px do centro): azul do contorno.
    const u8* edge = img.at(128 - 36, 128);
    AUREA_CHECK_MSG(edge[2] > 200 && edge[0] < 60, "contorno azul ausente");
    (void)write_png("forma_contorno.png", img);
}

AUREA_TEST(Gpu, TextRendersCrispWithStrokeAndStaysCentered) {
    AUREA_REQUIRE_GPU();
    Scene3DRig rig(512, 288);
    auto id = rig.e.add_text("Aurea");
    AUREA_CHECK(id.ok());
    if (!id.ok()) return;
    const Image8 a = rig.capture(512);
    const f32 cov = coverage(a);
    AUREA_CHECK_MSG(cov > 0.004f && cov < 0.3f, "texto sem pixels");
    // Branco puro em algum lugar (miolo das letras).
    u32 white = 0;
    for (usize i = 0; i + 3 < a.rgba.size(); i += 4) white += a.rgba[i] > 245 && a.rgba[i + 1] > 245 && a.rgba[i + 2] > 245;
    AUREA_CHECK(white > 50);
    (void)write_png("texto_simples.png", a);

    // Cor, contorno e duas linhas: a caixa cresce mas o centro fica.
    bridge::LayerDetailPOD d0{};
    AUREA_CHECK(rig.e.query_layer_detail(*id, d0));
    Command col;
    col.type = CommandType::TextSetColor;
    col.text_color.layer = LayerId::unpack(*id);
    col.text_color.r = 1; col.text_color.g = 0.8f; col.text_color.b = 0; col.text_color.a = 1;
    AUREA_CHECK(rig.e.apply_command(col).ok());
    Command sw;
    sw.type = CommandType::TextSetStrokeWidth;
    sw.text_stroke_width.layer = LayerId::unpack(*id);
    sw.text_stroke_width.width = 4.0f;
    AUREA_CHECK(rig.e.apply_command(sw).ok());
    Command sc;
    sc.type = CommandType::TextSetStrokeColor;
    sc.text_color.layer = LayerId::unpack(*id);
    sc.text_color.r = 0; sc.text_color.g = 0; sc.text_color.b = 1; sc.text_color.a = 1;
    AUREA_CHECK(rig.e.apply_command(sc).ok());
    const char* two = "Aurea\nEditor";
    Command ct;
    ct.type = CommandType::TextSetContent;
    ct.layer_ref.layer = LayerId::unpack(*id);
    AUREA_CHECK(rig.e.apply_command(ct, two).ok());
    bridge::LayerDetailPOD d1{};
    AUREA_CHECK(rig.e.query_layer_detail(*id, d1));
    AUREA_CHECK(d1.sourceHeight > d0.sourceHeight * 1.6f);             // duas linhas
    AUREA_CHECK_NEAR(d1.anchor[0], d1.sourceWidth * 0.5f, 1.0f);       // âncora no centro
    AUREA_CHECK_NEAR(d1.anchor[1], d1.sourceHeight * 0.5f, 1.0f);
    const Image8 b = rig.capture(512);
    u32 yellow = 0, blue = 0;
    for (usize i = 0; i + 3 < b.rgba.size(); i += 4) {
        yellow += b.rgba[i] > 230 && b.rgba[i + 1] > 180 && b.rgba[i + 2] < 40;
        blue += b.rgba[i] < 40 && b.rgba[i + 1] < 40 && b.rgba[i + 2] > 200;
    }
    AUREA_CHECK(yellow > 50);
    AUREA_CHECK(blue > 50);
    (void)write_png("texto_contorno.png", b);
}

namespace {
/// Caixa dos pixels acesos (>8) de uma captura.
struct Box8 { u32 x0 = ~0u, y0 = ~0u, x1 = 0, y1 = 0; u32 w() const { return x1 >= x0 ? x1 - x0 + 1 : 0; } u32 h() const { return y1 >= y0 ? y1 - y0 + 1 : 0; } };
Box8 lit_box(const Image8& img) {
    Box8 b;
    for (u32 y = 0; y < img.height; ++y) for (u32 x = 0; x < img.width; ++x) {
        const u8* p = img.at(x, y);
        if (p[0] > 8 || p[1] > 8 || p[2] > 8) { b.x0 = std::min(b.x0, x); b.y0 = std::min(b.y0, y); b.x1 = std::max(b.x1, x); b.y1 = std::max(b.y1, y); }
    }
    return b;
}
} // namespace

AUREA_TEST(Gpu, TwoDLayerRotationXYIsRealPerspective) {
    AUREA_REQUIRE_GPU();
    Scene3DRig rig(400, 400);
    auto id = rig.e.add_shape(10);   // quadrado
    AUREA_CHECK(id.ok());
    const Image8 flat = rig.capture(400);
    const Box8 b0 = lit_box(flat);
    auto rot = [&](f32 rx, f32 ry, f32 rz) {
        Command c;
        c.type = CommandType::LayerSetRotation;
        c.rotation.layer = LayerId::unpack(*id);
        c.rotation.rx = rx; c.rotation.ry = ry; c.rotation.rz = rz;
        AUREA_CHECK(rig.e.apply_command(c).ok());
    };
    rot(60, 0, 0);
    const Box8 bx = lit_box(rig.capture(400));
    rot(0, 60, 0);
    const Box8 by = lit_box(rig.capture(400));
    rot(0, 0, 0);
    const Image8 back = rig.capture(400);
    std::printf("    quadrado %ux%u; X60 %ux%u; Y60 %ux%u\n", b0.w(), b0.h(), bx.w(), bx.h(), by.w(), by.h());
    // X 60°: a altura cai para ~cos 60 = metade (perspectiva: ±15%); a largura quase igual.
    AUREA_CHECK(bx.h() < b0.h() * 0.65f && bx.h() > b0.h() * 0.35f);
    AUREA_CHECK(bx.w() > b0.w() * 0.8f);
    // Y 60°: a largura cai para ~metade.
    AUREA_CHECK(by.w() < b0.w() * 0.65f && by.w() > b0.w() * 0.35f);
    AUREA_CHECK(by.h() > b0.h() * 0.8f);
    // Voltar a zero: o mesmo quadro do 2D (caminho 2D de novo).
    u32 worst = 0;
    for (usize i = 0; i < flat.rgba.size() && i < back.rgba.size(); ++i) worst = std::max<u32>(worst, static_cast<u32>(std::abs(flat.rgba[i] - back.rgba[i])));
    AUREA_CHECK(worst <= 2);
}

AUREA_TEST(Gpu, LayersRotatedAroundYStayOnScreen) {
    AUREA_REQUIRE_GPU();
    static const char* const kNames[] = {"2D", "marcada 3D", "camera ativa", "filha de nulo 2D", "dentro de grupo", "grupo girado",
                                         "imagem", "imagem filha de nulo 2D", "blend Tela", "efeito", "motion blur", "camera movida"};
    for (u32 mode = 0; mode < 12; ++mode) {
        Scene3DRig rig(640, 360);
        std::vector<u8> pixels(96 * 96 * 4, 255);
        const bool image = mode == 6 || mode == 7;
        const auto shape = image ? rig.e.import_image(pixels.data(), 96, 96, "imagem") : rig.e.add_shape(10);
        AUREA_CHECK(shape.ok()); if (!shape.ok()) return;
        Composition* comp = rig.e.project()->timeline().composition(rig.e.project()->timeline().current());
        Layer* layer = comp->layer(LayerId::unpack(*shape));
        layer->transform.position = Vec3{200, 110, 0};
        u64 target = *shape;
        if (mode == 1) layer->threeD = true;
        if (mode == 2) { const auto camera = rig.e.add_camera(); AUREA_CHECK(camera.ok()); }
        if (mode == 8) layer->blendMode = BlendMode::Screen;
        if (mode == 9) {
            Command add; add.type = CommandType::EffectAdd; add.effect_add.layer = LayerId::unpack(*shape);
            add.effect_add.effectType = effect_type_id(effect_keys::kSaturation); add.effect_add.index = kInvalidIndex;
            AUREA_CHECK(rig.e.apply_command(add).ok());
        }
        if (mode == 10) AUREA_CHECK(rig.e.set_motion_blur(*shape, true));
        if (mode == 11) {
            const auto camera = rig.e.add_camera();
            AUREA_CHECK(camera.ok()); if (!camera.ok()) return;
            comp->layer(LayerId::unpack(*camera))->transform.position.z -= 400;
        }
        if (mode == 3 || mode == 7) {
            const auto null = rig.e.add_null(false);
            AUREA_CHECK(null.ok()); if (!null.ok()) return;
            Command parent; parent.type = CommandType::LayerSetParent;
            parent.layer_parent.layer = LayerId::unpack(*shape); parent.layer_parent.parent = LayerId::unpack(*null);
            AUREA_CHECK(rig.e.apply_command(parent).ok());
            target = *null;
        }
        if (mode == 4 || mode == 5) {
            const u64 ids[] = {*shape};
            const auto group = rig.e.precompose(ids, 1);
            AUREA_CHECK(group.ok()); if (!group.ok()) return;
            if (mode == 5) target = *group;
        }
        const f32 before = coverage(rig.capture(640));
        for (const f32 ry : {27.6f, -27.6f}) {
            if (mode == 4) continue;   // a camada de dentro não é a atual
            Command rotate; rotate.type = CommandType::LayerSetRotation;
            rotate.rotation.layer = LayerId::unpack(target); rotate.rotation.rx = 0; rotate.rotation.ry = ry; rotate.rotation.rz = 0;
            AUREA_CHECK(rig.e.apply_command(rotate).ok());
            const f32 after = coverage(rig.capture(640));
            std::printf("    %s: Y %.1f cobertura %.4f -> %.4f\n", kNames[mode], ry, before, after);
            // Camera movida: leaving Y=0 makes a 2D layer adopt the scene camera,
            // so it jumps to that camera's framing. Printed, not yet decided.
            if (mode != 11) AUREA_CHECK_MSG(after > before * 0.5f, kNames[mode]);
        }
    }
}

AUREA_TEST(Gpu, ChildOfMovedNullRendersWhole) {
    AUREA_REQUIRE_GPU();
    Scene3DRig rig(640, 360);
    auto tid = rig.e.add_text("Texto Aurea");
    AUREA_CHECK(tid.ok());
    const Box8 b0 = lit_box(rig.capture(640));
    auto nid = rig.e.add_null(false);
    AUREA_CHECK(nid.ok());
    Command pc;
    pc.type = CommandType::LayerSetParent;
    pc.layer_parent.layer = LayerId::unpack(*tid);
    pc.layer_parent.parent = LayerId::unpack(*nid);
    AUREA_CHECK(rig.e.apply_command(pc).ok());
    const Box8 b1 = lit_box(rig.capture(640));
    Command mv;
    mv.type = CommandType::LayerSetPosition;
    mv.position.layer = LayerId::unpack(*nid);
    mv.position.x = 320; mv.position.y = 80; mv.position.z = 0;
    AUREA_CHECK(rig.e.apply_command(mv).ok());
    const Box8 b2 = lit_box(rig.capture(640));
    std::printf("    texto %ux%u @%u,%u; com pai %ux%u @%u,%u; pai movido %ux%u @%u,%u\n",
                b0.w(), b0.h(), b0.x0, b0.y0, b1.w(), b1.h(), b1.x0, b1.y0, b2.w(), b2.h(), b2.x0, b2.y0);
    AUREA_CHECK(b1.x0 == b0.x0 && b1.y0 == b0.y0 && b1.w() == b0.w() && b1.h() == b0.h());
    AUREA_CHECK(b2.w() == b0.w() && b2.h() == b0.h());
    AUREA_CHECK(b2.y0 + 100 == b0.y0);
}

AUREA_TEST(Gpu, MotionBlurSmearsAlongTheMotionAndKeepsEnergy) {
    AUREA_REQUIRE_GPU();
    Scene3DRig rig(400, 200);
    auto id = rig.e.add_shape(10);   // quadrado
    AUREA_CHECK(id.ok());
    Composition* comp = rig.e.project()->timeline().composition(rig.e.project()->timeline().current());
    Layer* l = comp->layer(LayerId::unpack(*id));
    // 20 px por quadro na horizontal (keyframes lineares 0 → 10).
    Track& px = l->tracks.get_or_create(TrackProperty::PositionX);
    px.set(l->local_time(FrameIndex{0}), 100.0f);
    px.set(l->local_time(FrameIndex{10}), 300.0f);
    Command seek;
    seek.type = CommandType::PlaybackSeek;
    seek.seek.time = tick_at(FrameIndex{5}, 30.0);
    AUREA_CHECK(rig.e.apply_command(seek).ok());
    auto measure = [&](const Image8& img, u32& partial, f64& energy) {
        Box8 b = lit_box(img);
        partial = 0;
        energy = 0.0;
        const u32 y = (b.y0 + b.y1) / 2;
        for (u32 x = 0; x < img.width; ++x) {
            const u8 v = img.at(x, y)[0];
            if (v > 8 && v < 200) ++partial;
        }
        for (usize i = 0; i < img.rgba.size(); i += 4) energy += img.rgba[i];
        return b;
    };
    u32 p0 = 0, p1 = 0;
    f64 e0 = 0, e1 = 0;
    const Box8 sharp = measure(rig.capture(400), p0, e0);
    AUREA_CHECK(rig.e.set_motion_blur(*id, true));
    const Box8 blur = measure(rig.capture(400), p1, e1);
    std::printf("    sem desfoque %ux%u (%u meio-tons); com desfoque %ux%u (%u meio-tons); energia %.3f\n",
                sharp.w(), sharp.h(), p0, blur.w(), blur.h(), p1, e1 / e0);
    // 180° de obturador a 20 px/quadro = rastro de ~10 px (±3).
    AUREA_CHECK(blur.w() >= sharp.w() + 7 && blur.w() <= sharp.w() + 13);
    AUREA_CHECK(blur.h() == sharp.h());          // nada na vertical
    AUREA_CHECK(p1 >= 8 && p0 <= 2);              // ~5 px de degradê em cada borda
    // Energia em gama sRGB não é linear: tolerância larga, mas sem sumir/estourar.
    AUREA_CHECK(e1 / e0 > 0.85 && e1 / e0 < 1.15);
    // Parado: o desfoque não muda nada.
    px.clear();
    const Image8 still = rig.capture(400);
    AUREA_CHECK(rig.e.set_motion_blur(*id, false));
    const Image8 stillOff = rig.capture(400);
    u32 worst = 0;
    for (usize i = 0; i < still.rgba.size(); ++i) worst = std::max<u32>(worst, static_cast<u32>(std::abs(still.rgba[i] - stillOff.rgba[i])));
    AUREA_CHECK(worst <= 1);
}

AUREA_TEST(Gpu, PrecomposeLooksIdenticalAndTransformsAsOne) {
    AUREA_REQUIRE_GPU();
    Scene3DRig rig(320, 180);
    auto a = rig.e.add_shape(0);    // círculo
    auto b = rig.e.add_shape(9);    // seta
    AUREA_CHECK(a.ok() && b.ok());
    Composition* comp = rig.e.project()->timeline().composition(rig.e.project()->timeline().current());
    comp->layer(LayerId::unpack(*a))->transform.position = Vec3{100, 90, 0};
    comp->layer(LayerId::unpack(*b))->transform.position = Vec3{220, 90, 0};
    const Image8 before = rig.capture(320);
    const u64 ids[2] = {*a, *b};
    auto pre = rig.e.precompose(ids, 2);
    AUREA_CHECK(pre.ok());
    comp = rig.e.project()->timeline().composition(rig.e.project()->timeline().current());
    AUREA_CHECK_EQ(comp->layers().count(), 1u);
    const Image8 after = rig.capture(320);
    u32 worst = 0;
    for (usize i = 0; i < before.rgba.size() && i < after.rgba.size(); ++i)
        worst = std::max<u32>(worst, static_cast<u32>(std::abs(before.rgba[i] - after.rgba[i])));
    // Metade da escala: o conjunto encolhe junto, em volta do centro.
    Layer* p = comp->layer(LayerId::unpack(*pre));
    p->transform.scale = Vec3{0.5f, 0.5f, 1};
    const Box8 half = lit_box(rig.capture(320));
    const Box8 full = lit_box(before);
    std::printf("    pre-composicao: diferenca maxima %u; caixa %ux%u -> %ux%u\n", worst, full.w(), full.h(), half.w(), half.h());
    AUREA_CHECK(worst <= 2);
    AUREA_CHECK(std::abs(static_cast<i32>(half.w()) * 2 - static_cast<i32>(full.w())) <= 4);
    // Dentro dela: as duas camadas, nos mesmos tempos; voltar funciona.
    AUREA_CHECK(rig.e.open_precomp(*pre));
    AUREA_CHECK_EQ(rig.e.precomp_depth(), 1u);
    const Composition* child = rig.e.project()->timeline().composition(rig.e.project()->timeline().current());
    AUREA_CHECK(child && child->layers().count() == 2u);
    AUREA_CHECK(rig.e.close_precomp());
    AUREA_CHECK_EQ(rig.e.precomp_depth(), 0u);
    // Desfazer devolve as duas camadas à principal.
    Command u;
    u.type = CommandType::Undo;
    AUREA_CHECK(rig.e.apply_command(u).ok());   // a escala foi direta: desfaz o pré-compor
    comp = rig.e.project()->timeline().composition(rig.e.project()->timeline().current());
    AUREA_CHECK_EQ(comp->layers().count(), 2u);
}

AUREA_TEST(Gpu, PrecomposeChildOfOutsideParentStaysInPlace) {
    AUREA_REQUIRE_GPU();
    Scene3DRig rig(320, 180);
    auto nul = rig.e.add_null(false);
    auto shp = rig.e.add_shape(9);   // seta
    AUREA_CHECK(nul.ok() && shp.ok());
    Composition* comp = rig.e.project()->timeline().composition(rig.e.project()->timeline().current());
    Layer* n = comp->layer(LayerId::unpack(*nul));
    n->transform.position = Vec3{200, 70, 0};
    n->transform.rotation = Vec3{0, 0, 25};
    Command pc;
    pc.type = CommandType::LayerSetParent;
    pc.layer_parent.layer = LayerId::unpack(*shp);
    pc.layer_parent.parent = LayerId::unpack(*nul);
    AUREA_CHECK(rig.e.apply_command(pc).ok());
    n->transform.position = Vec3{230, 100, 0};   // o pai anda: a seta vai junto
    const Image8 before = rig.capture(320);
    const u64 ids[1] = {*shp};
    AUREA_CHECK(rig.e.precompose(ids, 1).ok());
    const Image8 after = rig.capture(320);
    u32 worst = 0;
    for (usize i = 0; i < before.rgba.size() && i < after.rgba.size(); ++i)
        worst = std::max<u32>(worst, static_cast<u32>(std::abs(before.rgba[i] - after.rgba[i])));
    std::printf("    filho de pai de fora: diferenca maxima %u\n", worst);
    AUREA_CHECK(worst <= 3);
}

AUREA_TEST(Gpu, ParticlesAreDeterministicAndSeekable) {
    AUREA_REQUIRE_GPU();
    Scene3DRig rig(320, 180);
    auto id = rig.e.add_particles(0);   // faiscas
    AUREA_CHECK(id.ok());
    // A acumulacao e medida por CONTAGEM, nao por area: com o tamanho fixo em
    // 1,5 px cada particula cobre o mesmo tanto em qualquer instante, e a
    // cobertura passa a ser proporcional ao numero de particulas vivas.
    //
    // Antes isto era medido com a arte padrao (que encolhe de 10 para 2 px ao
    // longo da vida): a area caia 25x enquanto a contagem subia 10x, e o
    // limiar de 3x media a razao entre as duas coisas — nao a acumulacao. O
    // teste passava por coincidencia com aquela arte, e quebrava a cada ajuste
    // de aparencia sem que nada de errado tivesse acontecido.
    AUREA_CHECK(rig.e.set_particle_param(*id, static_cast<u32>(ParticleParam::StartSize), 1.5f));
    AUREA_CHECK(rig.e.set_particle_param(*id, static_cast<u32>(ParticleParam::EndSize), 1.5f));
    // Rastro tambem desligado: o comprimento dele nao depende do tamanho e
    // encurta com a idade, o que confundiria contagem com arte de novo.
    AUREA_CHECK(rig.e.set_particle_param(*id, static_cast<u32>(ParticleParam::TrailLength), 0.0f));
    auto seekTo = [&](i64 f) {
        Command c;
        c.type = CommandType::PlaybackSeek;
        c.seek.time = tick_at(FrameIndex{f}, 30.0);
        AUREA_CHECK(rig.e.apply_command(c).ok());
    };
    seekTo(3);
    const f32 early = coverage(rig.capture(320));
    seekTo(30);
    const Image8 a = rig.capture(320);
    const f32 at1s = coverage(a);
    seekTo(90);
    (void)rig.capture(320);
    seekTo(30);   // voltar: o mesmo quadro, sem simulação a refazer
    const Image8 b = rig.capture(320);
    u32 worst = 0;
    for (usize i = 0; i < a.rgba.size() && i < b.rgba.size(); ++i)
        worst = std::max<u32>(worst, static_cast<u32>(std::abs(a.rgba[i] - b.rgba[i])));
    const Box8 box = lit_box(a);
    std::printf("    particulas: cobertura 0,1 s %.4f -> 1 s %.4f; caixa %ux%u; ida e volta diferenca %u\n",
                early, at1s, box.w(), box.h(), worst);
    AUREA_CHECK(at1s > early * 3.0f && at1s > 0.002f);
    AUREA_CHECK(worst == 0);
    // Jato para cima com gravidade: mais alto que largo.
    AUREA_CHECK(box.h() > box.w() / 2);
}

AUREA_TEST(Gpu, ParticularPresetsAllDrawAndDifferFromEachOther) {
    AUREA_REQUIRE_GPU();
    // Os dez presets precisam DESENHAR e precisam ser DIFERENTES entre si. Um
    // preset que nao desenha e um botao falso; dois presets iguais sao um
    // preset a menos do que a lista promete.
    std::vector<Image8> shots;
    for (u32 preset = 0; preset < 10; ++preset) {
        Scene3DRig rig(320, 180);
        auto id = rig.e.add_particles(preset);
        if (!id.ok()) { AUREA_CHECK(false); return; }
        Command c;
        c.type = CommandType::PlaybackSeek;
        c.seek.time = tick_at(FrameIndex{45}, 30.0);
        AUREA_CHECK(rig.e.apply_command(c).ok());
        const Image8 img = rig.capture(320);
        const f32 cov = coverage(img);
        std::printf("    preset %u: cobertura %.4f\n", preset, cov);
        AUREA_CHECK(cov > 0.001f);
        shots.push_back(img);
    }
    for (usize i = 0; i < shots.size(); ++i) {
        for (usize j = i + 1; j < shots.size(); ++j) {
            u32 worst = 0;
            for (usize k = 0; k < shots[i].rgba.size() && k < shots[j].rgba.size(); ++k)
                worst = std::max<u32>(worst, static_cast<u32>(std::abs(shots[i].rgba[k] - shots[j].rgba[k])));
            AUREA_CHECK(worst > 8);
        }
    }
}

AUREA_TEST(Gpu, ParticularIsDeterministicWithAuxTurbulenceAndCollision) {
    AUREA_REQUIRE_GPU();
    // Tudo o que o Particular acrescentou e FECHADO: com aux, turbulencia,
    // vortice e colisao ligados, seek repetido tem de dar o MESMO quadro — e
    // sem passar por nenhum estado acumulado entre quadros.
    Scene3DRig rig(320, 180);
    auto id = rig.e.add_particles(5);   // brasas: ja traz aux e turbulencia
    AUREA_CHECK(id.ok());
    AUREA_CHECK(rig.e.set_particle_param(*id, static_cast<u32>(ParticleParam::Vortex), 120.0f));
    AUREA_CHECK(rig.e.set_particle_param(*id, static_cast<u32>(ParticleParam::AuxCount), 4.0f));
    AUREA_CHECK(rig.e.set_particle_param(*id, static_cast<u32>(ParticleParam::Collision),
                                         static_cast<f32>(ParticleCollision::Plane)));
    AUREA_CHECK(rig.e.set_particle_param(*id, static_cast<u32>(ParticleParam::CollisionY), 60.0f));
    auto seekTo = [&](i64 f) {
        Command c;
        c.type = CommandType::PlaybackSeek;
        c.seek.time = tick_at(FrameIndex{f}, 30.0);
        AUREA_CHECK(rig.e.apply_command(c).ok());
    };
    seekTo(40);
    const Image8 a = rig.capture(320);
    seekTo(200);           // longe daqui: se houvesse estado, ele teria mudado
    (void)rig.capture(320);
    seekTo(40);
    const Image8 b = rig.capture(320);
    u32 worst = 0;
    for (usize i = 0; i < a.rgba.size() && i < b.rgba.size(); ++i)
        worst = std::max<u32>(worst, static_cast<u32>(std::abs(a.rgba[i] - b.rgba[i])));
    std::printf("    particular completo: ida e volta diferenca %u\n", worst);
    AUREA_CHECK(worst == 0);
    AUREA_CHECK(coverage(a) > 0.002f);
}

AUREA_TEST(Gpu, ParticularParamKeyframesDriveTheRender) {
    AUREA_REQUIRE_GPU();
    // Um parametro do Particular com keyframe tem de MUDAR o desenho no tempo:
    // a taxa vai de 0 a 400/s num segundo. Sem keyframes o valor parado ficaria
    // valendo em todo lugar e os dois instantes sairiam iguais.
    Scene3DRig rig(320, 180);
    auto id = rig.e.add_particles(2);   // poeira de luz
    AUREA_CHECK(id.ok());
    // Tamanho fixo e sem rastro: a cobertura volta a medir a CONTAGEM.
    AUREA_CHECK(rig.e.set_particle_param(*id, static_cast<u32>(ParticleParam::StartSize), 1.5f));
    AUREA_CHECK(rig.e.set_particle_param(*id, static_cast<u32>(ParticleParam::EndSize), 1.5f));
    AUREA_CHECK(rig.e.set_particle_param(*id, static_cast<u32>(ParticleParam::TrailLength), 0.0f));
    AUREA_CHECK(rig.e.set_particle_param(*id, static_cast<u32>(ParticleParam::StartOpacity), 1.0f));
    AUREA_CHECK(rig.e.set_particle_param(*id, static_cast<u32>(ParticleParam::EndOpacity), 1.0f));
    AUREA_CHECK(rig.e.set_particle_param(*id, static_cast<u32>(ParticleParam::Rate), 0.0f));
    auto seekTo = [&](i64 f) {
        Command c;
        c.type = CommandType::PlaybackSeek;
        c.seek.time = tick_at(FrameIndex{f}, 30.0);
        AUREA_CHECK(rig.e.apply_command(c).ok());
    };
    auto key = [&](i64 f, f32 v) {
        Command c;
        c.type = CommandType::KeyframeInsert;
        c.keyframe.track.layer = LayerId::unpack(*id);
        c.keyframe.track.property = TrackProperty::ParticleParam;
        c.keyframe.track.effectIndex = kInvalidIndex;
        c.keyframe.track.effectParamIndex = static_cast<u32>(ParticleParam::Rate);
        c.keyframe.time = FrameIndex{f};
        c.keyframe.value = v;
        AUREA_CHECK(rig.e.apply_command(c).ok());
    };
    seekTo(0);
    key(0, 0.0f);
    key(60, 400.0f);
    seekTo(6);
    const f32 early = coverage(rig.capture(320));
    seekTo(54);
    const f32 late = coverage(rig.capture(320));
    std::printf("    particular com keyframe na taxa: cobertura q6 %.4f -> q54 %.4f\n", early, late);
    AUREA_CHECK(late > early * 3.0f);
    AUREA_CHECK(late > 0.002f);
    // E o valor lido pela UI acompanha o instante (o controle mostra o que a
    // previa desenha), nao o campo parado.
    f32 out[static_cast<usize>(ParticleParam::Count)]{};
    AUREA_CHECK(rig.e.query_particles(*id, out));
    const f32 shownLate = out[static_cast<usize>(ParticleParam::Rate)];
    seekTo(6);
    AUREA_CHECK(rig.e.query_particles(*id, out));
    const f32 shownEarly = out[static_cast<usize>(ParticleParam::Rate)];
    std::printf("    taxa lida: q54 %.1f -> q6 %.1f\n", shownLate, shownEarly);
    AUREA_CHECK(shownLate > shownEarly * 3.0f);
}

// -----------------------------------------------------------------------------
// Efeito + 3D
// -----------------------------------------------------------------------------

namespace {

/// Um quadrado claro no meio da composição — a camada que tem de aparecer.
LayerId lit_square(Scene3DRig& rig, f32 size = 90.0f) {
    Composition* comp = rig.e.project()->timeline().composition(rig.e.project()->timeline().current());
    const LayerId id = comp->add_layer(LayerKind::Shape, "quadrado");
    Layer* l = comp->layer(id);
    l->shape.shapeType = 0;   // retângulo SDF
    l->shape.bounds = Rect{0.0f, 0.0f, size, size};
    l->shape.cornerRadius = 8.0f;
    l->shape.fillColor = Vec4{1.0f, 1.0f, 1.0f, 1.0f};
    l->shape.filled = true;
    l->transform.anchor = Vec3{size * 0.5f, size * 0.5f, 0.0f};
    l->transform.position = Vec3{160.0f, 90.0f, 0.0f};
    l->end = FrameIndex{120};
    return id;
}

void push_effect(Scene3DRig& rig, LayerId id, const char* key) {
    Composition* comp = rig.e.project()->timeline().composition(rig.e.project()->timeline().current());
    Layer* l = comp->layer(id);
    EffectInstance inst;
    inst.id = l->alloc_effect_id();
    inst.type = effect_type_id(key);
    initialize_instance(inst, *gpu().effects.params(inst.type));
    // Um raio de verdade: com o padrão (0) o desfoque é identidade e nem chega
    // a montar passes — o teste passaria sem exercitar nada.
    if (key && (std::strstr(key, "blur") || std::strstr(key, "glow")) && !inst.params.empty()) {
        inst.params[0].constant.v[0] = 12.0f;
    }
    l->effects.push_back(std::move(inst));
}

/// Que tipo de camada entra no teste.
enum class Camada { Forma, Imagem, Texto };

/// Cria a camada do teste na composição atual.
LayerId camada(Scene3DRig& rig, Camada tipo) {
    if (tipo == Camada::Forma) return lit_square(rig);
    if (tipo == Camada::Texto) {
        auto id = rig.e.add_text("Aurea");
        AUREA_CHECK(id.ok());
        Composition* comp = rig.e.project()->timeline().composition(rig.e.project()->timeline().current());
        Layer* l = comp->layer(LayerId::unpack(*id));
        l->transform.position = Vec3{160.0f, 90.0f, 0.0f};
        l->end = FrameIndex{120};
        return LayerId::unpack(*id);
    }
    // Imagem: um quadrado claro 60×60 importado.
    std::vector<u8> px(60 * 60 * 4, 255);
    auto id = rig.e.import_image(px.data(), 60, 60, "quadrado.png", nullptr);
    AUREA_CHECK(id.ok());
    Composition* comp = rig.e.project()->timeline().composition(rig.e.project()->timeline().current());
    Layer* l = comp->layer(LayerId::unpack(*id));
    l->transform.position = Vec3{160.0f, 90.0f, 0.0f};
    l->end = FrameIndex{120};
    return LayerId::unpack(*id);
}

/// Pixels acesos da camada, com/sem efeito e com/sem 3D.
u32 lit_square_px(Camada tipo, bool threeD, const char* key, u32 howMany = 1) {
    Scene3DRig rig(320, 180);
    const LayerId id = camada(rig, tipo);
    for (u32 i = 0; key && i < howMany; ++i) push_effect(rig, id, key);
    Composition* comp = rig.e.project()->timeline().composition(rig.e.project()->timeline().current());
    comp->layer(id)->threeD = threeD;
    Command c;
    c.type = CommandType::PlaybackSeek;
    c.seek.time = tick_at(FrameIndex{10}, 30.0);
    AUREA_CHECK(rig.e.apply_command(c).ok());
    const Box8 box = lit_box(rig.capture(320));
    return box.w() * box.h();
}

} // namespace

AUREA_TEST(Gpu, EffectOnA3DLayerStillDraws) {
    AUREA_REQUIRE_GPU();
    // O caso relatado: camada -> efeito -> ligar 3D -> a camada some.
    // Forma, imagem e texto, cada um com e sem 3D, com o mesmo desfoque.
    for (Camada tipo : {Camada::Forma, Camada::Imagem, Camada::Texto}) {
        const u32 semEfeito2D = lit_square_px(tipo, false, nullptr);
        const u32 semEfeito3D = lit_square_px(tipo, true, nullptr);
        const u32 comEfeito2D = lit_square_px(tipo, false, effect_keys::kGaussianBlur);
        const u32 comEfeito3D = lit_square_px(tipo, true, effect_keys::kGaussianBlur);
        std::printf("    camada %d: 2D %u, 3D %u, 2D+efeito %u, 3D+efeito %u\n",
                    static_cast<int>(tipo), semEfeito2D, semEfeito3D, comEfeito2D, comEfeito3D);
        AUREA_CHECK(semEfeito2D > 500u);
        AUREA_CHECK(semEfeito3D > 500u);
        AUREA_CHECK(comEfeito2D > 500u);
        AUREA_CHECK(comEfeito3D > 500u);
    }
}

AUREA_TEST(Gpu, SeveralEffectsKeepThe3DLayerVisible) {
    AUREA_REQUIRE_GPU();
    // Cada família de efeito passa por um caminho diferente no grafo (um passe
    // só, brilho com passe extra, nitidez com dois alvos). Todos têm de
    // entregar a textura da camada para a superfície 3D.
    struct Caso { const char* key; const char* nome; };
    const Caso casos[] = {
        {effect_keys::kExposure, "exposicao"},
        {effect_keys::kSaturation, "saturacao"},
        {effect_keys::kGaussianBlur, "desfoque"},
        {effect_keys::kSharpen, "nitidez"},
        {effect_keys::kGlow, "brilho"},
        {effect_keys::kDeepGlow, "brilho profundo"},
    };
    for (const Caso& c : casos) {
        const u32 sem = lit_square_px(Camada::Forma, false, c.key);
        const u32 com = lit_square_px(Camada::Forma, true, c.key);
        std::printf("    %-16s 2D %u; 3D %u\n", c.nome, sem, com);
        AUREA_CHECK(sem > 500u);
        AUREA_CHECK(com > 500u);
    }
}

AUREA_TEST(Gpu, EffectStackOnA3DLayerStillDraws) {
    AUREA_REQUIRE_GPU();
    // Dois efeitos + 3D: o empilhamento não pode cortar a textura da camada.
    const u32 um = lit_square_px(Camada::Forma, true, effect_keys::kGaussianBlur, 1);
    const u32 dois = lit_square_px(Camada::Forma, true, effect_keys::kGaussianBlur, 2);
    std::printf("    pilha + 3D: um efeito %u; dois %u\n", um, dois);
    AUREA_CHECK(um > 1000u);
    AUREA_CHECK(dois > 1000u);
}

AUREA_TEST(Gpu, TransitionsFadeAndSlideAtTheEdges) {
    AUREA_REQUIRE_GPU();
    Scene3DRig rig(320, 180);
    auto id = rig.e.add_shape(10);
    AUREA_CHECK(id.ok());
    auto seekTo = [&](i64 f) {
        Command c;
        c.type = CommandType::PlaybackSeek;
        c.seek.time = tick_at(FrameIndex{f}, 30.0);
        AUREA_CHECK(rig.e.apply_command(c).ok());
    };
    auto energy = [](const Image8& img) { f64 e = 0; for (usize i = 0; i < img.rgba.size(); i += 4) e += img.rgba[i]; return e; };
    seekTo(20);
    const Image8 full = rig.capture(320);
    const Box8 fb = lit_box(full);
    AUREA_CHECK(rig.e.set_transition(*id, false, 1, 10));   // dissolver 10 quadros
    seekTo(0);
    const f64 e0 = energy(rig.capture(320));
    seekTo(5);
    const f64 e5 = energy(rig.capture(320));
    seekTo(20);
    const Image8 after = rig.capture(320);
    u32 worst = 0;
    for (usize i = 0; i < full.rgba.size(); ++i) worst = std::max<u32>(worst, static_cast<u32>(std::abs(full.rgba[i] - after.rgba[i])));
    // Deslizar para cima: no meio da entrada a caixa está mais baixa.
    AUREA_CHECK(rig.e.set_transition(*id, false, 2, 10));
    seekTo(5);
    const Box8 sb = lit_box(rig.capture(320));
    std::printf("    dissolver: q0 %.3f q5 %.3f do cheio; depois diferenca %u; deslizar: y %u -> %u\n",
                e0 / energy(full), e5 / energy(full), worst, fb.y0, sb.y0);
    AUREA_CHECK(e0 / energy(full) < 0.01);
    AUREA_CHECK(e5 / energy(full) > 0.3 && e5 / energy(full) < 0.95);
    AUREA_CHECK(worst == 0);
    AUREA_CHECK(sb.y0 > fb.y0 + 5);
}

AUREA_TEST(Gpu, EchoTrailsAndRgbTimeSplitsChannels) {
    AUREA_REQUIRE_GPU();
    Scene3DRig rig(400, 200);
    auto id = rig.e.add_shape(10);
    AUREA_CHECK(id.ok());
    Composition* comp = rig.e.project()->timeline().composition(rig.e.project()->timeline().current());
    Layer* l = comp->layer(LayerId::unpack(*id));
    l->transform.scale = Vec3{0.4f, 0.4f, 1};   // quadrado pequeno (24 px)
    Track& px = l->tracks.get_or_create(TrackProperty::PositionX);
    px.set(l->local_time(FrameIndex{0}), 60.0f);
    px.set(l->local_time(FrameIndex{15}), 360.0f);   // 20 px/quadro
    Command seek;
    seek.type = CommandType::PlaybackSeek;
    seek.seek.time = tick_at(FrameIndex{12}, 30.0);
    AUREA_CHECK(rig.e.apply_command(seek).ok());
    const Box8 plain = lit_box(rig.capture(400));
    AUREA_CHECK(rig.e.set_echo(*id, 3, 3.0f, 0.5f));
    const Image8 ec = rig.capture(400);
    const Box8 echoBox = lit_box(ec);
    // A cópia mais velha (9 quadros = 180 px atrás) é mais fraca que a atual.
    const u32 y = (plain.y0 + plain.y1) / 2;
    const u8 now = ec.at((plain.x0 + plain.x1) / 2, y)[0];
    const u8 old = ec.at((plain.x0 + plain.x1) / 2 - 180, y)[0];
    AUREA_CHECK(rig.e.set_echo(*id, 0, 3.0f, 0.5f));
    AUREA_CHECK(rig.e.set_rgb_time(*id, 2.0f));
    const Image8 rgb = rig.capture(400);
    const u8* lead = rgb.at(plain.x1 - 3, y);             // só a amostra atual (vermelho) chega aqui
    const u8* tail = rgb.at(plain.x0 - 80 + 3, y);        // só a de 4 quadros atrás (azul)
    std::printf("    eco: caixa %u -> %u px; atual %u, mais velha %u; rgb: frente (%u,%u,%u) cauda (%u,%u,%u)\n",
                plain.w(), echoBox.w(), now, old, lead[0], lead[1], lead[2], tail[0], tail[1], tail[2]);
    AUREA_CHECK(echoBox.w() >= plain.w() + 170);
    AUREA_CHECK(old > 20 && old < now);
    AUREA_CHECK(lead[0] > 200 && lead[1] < 20 && lead[2] < 20);
    AUREA_CHECK(tail[2] > 200 && tail[0] < 20 && tail[1] < 20);

    // Eco como EFEITO ("Eco e rastro"): o mesmo quadro do eco antigo da camada.
    auto diff8 = [](const Image8& a, const Image8& b) {
        u32 w = 0;
        for (usize k = 0; k < a.rgba.size() && k < b.rgba.size(); ++k) w = std::max<u32>(w, static_cast<u32>(std::abs(a.rgba[k] - b.rgba[k])));
        return a.rgba.size() == b.rgba.size() ? w : 999u;
    };
    AUREA_CHECK(rig.e.set_rgb_time(*id, 0.0f));
    AUREA_CHECK(rig.e.set_echo(*id, 3, 3.0f, 0.5f));
    const Image8 viaLayer = rig.capture(400);
    AUREA_CHECK(rig.e.set_echo(*id, 0, 3.0f, 0.5f));
    const EffectTypeId echoType = rig.e.effects().find_key(effect_keys::kEchoTrail);
    Command add;
    add.type = CommandType::EffectAdd;
    add.effect_add.layer = LayerId::unpack(*id);
    add.effect_add.effectType = echoType;
    add.effect_add.index = 0xFFFFFFFFu;
    AUREA_CHECK(rig.e.apply_command(add).ok());
    l = comp->layer(LayerId::unpack(*id));
    AUREA_CHECK_EQ(l->effects.size(), 1u);
    l->effects[0].params[0].constant = ParamValue::scalar(3.0f);
    l->effects[0].params[1].constant = ParamValue::scalar(3.0f);
    l->effects[0].params[2].constant = ParamValue::scalar(0.5f);
    const Image8 viaEffect = rig.capture(400);
    const u32 effDiff = diff8(viaLayer, viaEffect);
    // Projeto antigo (eco nos campos da camada) abre com o efeito no lugar.
    l->effects.clear();
    AUREA_CHECK(rig.e.set_echo(*id, 3, 3.0f, 0.5f));
    const std::string path = std::string(std::getenv("TEMP") ? std::getenv("TEMP") : ".") + "/aurea_teste_eco.aurea";
    AUREA_CHECK(rig.e.save_project(path.c_str()).ok());
    AUREA_CHECK(rig.e.load_project(path.c_str()).ok());
    AUREA_CHECK(rig.e.apply_command(seek).ok());
    comp = rig.e.project()->timeline().composition(rig.e.project()->timeline().current());
    l = comp->layer(LayerId::unpack(*id));
    AUREA_CHECK(l != nullptr);
    u32 migDiff = 999;
    if (l) {
        AUREA_CHECK(l->echoCount == 0 && l->effects.size() == 1 && l->effects[0].type == echoType);
        migDiff = diff8(viaLayer, rig.capture(400));
    }
    std::printf("    eco como efeito: dif %u; projeto antigo migrado: dif %u\n", effDiff, migDiff);
    AUREA_CHECK(effDiff <= 1);
    AUREA_CHECK(migDiff <= 1);
    std::remove(path.c_str());
}

AUREA_TEST(Gpu, StressThreeHundredAnimatedLayers) {
    AUREA_REQUIRE_GPU();
    Scene3DRig rig(640, 360);
    Composition* comp = rig.e.project()->timeline().composition(rig.e.project()->timeline().current());
    const u64 t0 = monotonic_ns();
    for (u32 i = 0; i < 300; ++i) {
        auto id = rig.e.add_shape(i % 11);
        if (!id.ok()) { AUREA_CHECK(false); return; }
        Layer* l = comp->layer(LayerId::unpack(*id));
        l->transform.scale = Vec3{0.15f, 0.15f, 1};
        Track& x = l->tracks.get_or_create(TrackProperty::PositionX);
        Track& r = l->tracks.get_or_create(TrackProperty::RotationZ);
        for (i64 k = 0; k < 10; ++k) {   // 3000 keyframes de posição + 3000 de rotação
            x.set(FrameIndex{k * 6}, static_cast<f32>((i * 37 + k * 50) % 640));
            r.set(FrameIndex{k * 6}, static_cast<f32>(k * 36));
        }
    }
    const f64 buildMs = static_cast<f64>(monotonic_ns() - t0) / 1e6;
    (void)rig.capture(640);   // pipelines prontos
    const u64 t1 = monotonic_ns();
    constexpr int kFrames = 10;
    for (int f = 0; f < kFrames; ++f) {
        Command c;
        c.type = CommandType::PlaybackSeek;
        c.seek.time = tick_at(FrameIndex{f * 5}, 30.0);
        AUREA_CHECK(rig.e.apply_command(c).ok());
        (void)rig.capture(640);
    }
    const f64 frameMs = static_cast<f64>(monotonic_ns() - t1) / 1e6 / kFrames;
    const std::string path = std::string(std::getenv("TEMP") ? std::getenv("TEMP") : ".") + "/aurea_estresse.aurea";
    const u64 t2 = monotonic_ns();
    AUREA_CHECK(rig.e.save_project(path.c_str()).ok());
    const f64 saveMs = static_cast<f64>(monotonic_ns() - t2) / 1e6;
    FILE* fp = std::fopen(path.c_str(), "rb");
    long bytes = 0;
    if (fp) { std::fseek(fp, 0, SEEK_END); bytes = std::ftell(fp); std::fclose(fp); }
    const u64 t3 = monotonic_ns();
    AUREA_CHECK(rig.e.load_project(path.c_str()).ok());
    const f64 loadMs = static_cast<f64>(monotonic_ns() - t3) / 1e6;
    comp = rig.e.project()->timeline().composition(rig.e.project()->timeline().current());
    AUREA_CHECK_EQ(comp->layers().count(), 300u);
    std::printf("    300 camadas / 6000 keyframes: montar %.0f ms, quadro (captura) %.1f ms, salvar %.1f ms (%ld KB), abrir %.1f ms\n",
                buildMs, frameMs, saveMs, bytes / 1024, loadMs);
    AUREA_CHECK(frameMs < 500.0);
    AUREA_CHECK(loadMs < 2000.0);
    std::remove(path.c_str());
}

AUREA_TEST(Gpu, Scene3DLodDropsTrianglesWhenSmallOnScreen) {
    AUREA_REQUIRE_GPU();
    const std::string path = gltf_data("DamagedHelmet.glb");
    if (!file_exists(path)) return;
    Scene3DRig rig(512, 288);
    ModelImport mi;
    mi.path = path;
    auto id = rig.e.import_model(mi);
    AUREA_CHECK(id.ok());
    if (!id.ok()) return;
    (void)rig.capture(512);
    const u32 near = rig.e.renderer().scene_stats().triangles;
    Composition* comp = rig.e.project()->timeline().composition(rig.e.project()->timeline().current());
    Layer* l = comp->layer(LayerId::unpack(*id));
    const Vec3 s0 = l->transform.scale;
    l->transform.scale = s0 * 0.25f;
    (void)rig.capture(512);
    const u32 mid = rig.e.renderer().scene_stats().triangles;
    l->transform.scale = s0 * 0.08f;
    (void)rig.capture(512);
    const u32 far = rig.e.renderer().scene_stats().triangles;
    std::printf("    LOD na tela: perto %u, 1/4 %u, 1/12 %u triangulos\n", near, mid, far);
    AUREA_CHECK(near >= 15000);
    AUREA_CHECK(far < near / 2);
    AUREA_CHECK(far <= mid);
}

namespace {
/// HDRI Radiance mínimo (sem RLE): metade de cima = `top`, de baixo = `bottom`.
std::string write_test_hdr(Vec3 top, Vec3 bottom, const char* suffix = "") {
    const u32 w = 64, h = 32;
    const std::string path = std::string(std::getenv("TEMP") ? std::getenv("TEMP") : ".") + "/aurea_teste" + suffix + ".hdr";
    FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) return {};
    std::fprintf(f, "#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y %u +X %u\n", h, w);
    auto rgbe = [](Vec3 c, u8* o) {
        const f32 m = std::max(c.x, std::max(c.y, c.z));
        if (m < 1e-32f) { o[0] = o[1] = o[2] = o[3] = 0; return; }
        int e = 0;
        const f32 k = std::frexp(m, &e) * 256.0f / m;
        o[0] = static_cast<u8>(c.x * k); o[1] = static_cast<u8>(c.y * k); o[2] = static_cast<u8>(c.z * k);
        o[3] = static_cast<u8>(e + 128);
    };
    for (u32 y = 0; y < h; ++y) {
        for (u32 x = 0; x < w; ++x) {
            u8 px[4];
            rgbe(y < h / 2 ? top : bottom, px);
            std::fwrite(px, 1, 4, f);
        }
    }
    std::fclose(f);
    return path;
}
} // namespace

AUREA_TEST(Gpu, HdriLightsTheModelAndSurvivesReopen) {
    AUREA_REQUIRE_GPU();
    const std::string model = gltf_data("DamagedHelmet.glb");
    if (!file_exists(model)) return;
    Scene3DRig rig(320, 180);
    ModelImport mi;
    mi.path = model;
    AUREA_CHECK(rig.e.import_model(mi).ok());
    auto tint = [](const Image8& img) {
        f64 r = 0, g = 0;
        for (usize i = 0; i < img.rgba.size(); i += 4) { r += img.rgba[i]; g += img.rgba[i + 1]; }
        return r / std::max(1.0, g);
    };
    const f64 studio = tint(rig.capture(320));
    const std::string hdr = write_test_hdr(Vec3{4.0f, 0.3f, 0.2f}, Vec3{0.6f, 0.05f, 0.03f});
    auto id = rig.e.import_hdri(hdr.c_str());
    AUREA_CHECK(id.ok());
    const f64 red = tint(rig.capture(320));
    std::printf("    hdri: vermelho/verde estudio %.3f -> hdri vermelho %.3f\n", studio, red);
    AUREA_CHECK(red > studio * 1.3);
    // Salvar e reabrir: o HDRI volta (lido do arquivo).
    const std::string path = std::string(std::getenv("TEMP") ? std::getenv("TEMP") : ".") + "/aurea_teste_hdri.aurea";
    AUREA_CHECK(rig.e.save_project(path.c_str()).ok());
    AUREA_CHECK(rig.e.load_project(path.c_str()).ok());
    const f64 back = tint(rig.capture(320));
    std::printf("    reaberto: %.3f\n", back);
    AUREA_CHECK(std::fabs(back - red) < 0.05 * red);
    // Two projects reuse the same AssetId slots. A cached HDRI belongs to its
    // project, so reopening red after green must decode red again (and vice
    // versa), rather than returning the previous project's cached pixels.
    const std::string greenHdr = write_test_hdr(Vec3{0.2f, 4.0f, 0.3f}, Vec3{0.03f, 0.6f, 0.05f}, "_green");
    const std::string greenProject = path + ".green.aurea";
    AUREA_CHECK(rig.e.new_project(320, 180, 30.0, "green HDRI").ok());
    AUREA_CHECK(rig.e.import_model(mi).ok());
    const auto greenId = rig.e.import_hdri(greenHdr.c_str());
    AUREA_CHECK(greenId.ok());
    if (!greenId.ok() || !id.ok()) return;
    AUREA_CHECK_EQ(*greenId, *id);
    const f64 green = tint(rig.capture(320));
    AUREA_CHECK(green < studio * 0.8);
    AUREA_CHECK(rig.e.save_project(greenProject.c_str()).ok());
    AUREA_CHECK(rig.e.load_project(path.c_str()).ok());
    const f64 redAgain = tint(rig.capture(320));
    AUREA_CHECK(std::fabs(redAgain - red) < 0.05 * red);
    AUREA_CHECK(rig.e.load_project(greenProject.c_str()).ok());
    const f64 greenAgain = tint(rig.capture(320));
    AUREA_CHECK(std::fabs(greenAgain - green) < 0.05 * green);
    std::printf("    same asset id, different projects: red %.3f / green %.3f / red %.3f / green %.3f\n",
                red, green, redAgain, greenAgain);
    // A failed lookup is cached too. Restore the companion file and reopen
    // the project: it must leave the neutral studio and resolve the HDRI.
    const std::string hiddenGreen = greenHdr + ".missing";
    AUREA_CHECK(std::rename(greenHdr.c_str(), hiddenGreen.c_str()) == 0);
    AUREA_CHECK(rig.e.load_project(greenProject.c_str()).ok());
    const f64 missing = tint(rig.capture(320));
    AUREA_CHECK(std::fabs(missing - studio) < 0.05 * studio);
    AUREA_CHECK(std::rename(hiddenGreen.c_str(), greenHdr.c_str()) == 0);
    AUREA_CHECK(rig.e.load_project(greenProject.c_str()).ok());
    const f64 restored = tint(rig.capture(320));
    AUREA_CHECK(std::fabs(restored - green) < 0.05 * green);
    std::printf("    restored companion after cached miss: %.3f -> %.3f\n", missing, restored);
    // Voltar ao estúdio.
    AUREA_CHECK(rig.e.clear_hdri());
    const f64 again = tint(rig.capture(320));
    AUREA_CHECK(std::fabs(again - studio) < 0.05 * studio);
    std::remove(path.c_str());
    std::remove(hdr.c_str());
    std::remove(greenProject.c_str());
    std::remove(greenHdr.c_str());
}

namespace {
u32 max_diff(const Image8& a, const Image8& b) {
    u32 w = 0;
    for (usize i = 0; i < a.rgba.size() && i < b.rgba.size(); ++i) w = std::max<u32>(w, static_cast<u32>(std::abs(a.rgba[i] - b.rgba[i])));
    return w;
}
void set_parent(Engine& e, u64 child, u64 parent) {
    Command pc;
    pc.type = CommandType::LayerSetParent;
    pc.layer_parent.layer = LayerId::unpack(child);
    pc.layer_parent.parent = parent ? LayerId::unpack(parent) : LayerId{};
    AUREA_CHECK(e.apply_command(pc).ok());
}
void seek_frame(Engine& e, i64 f) {
    Command c;
    c.type = CommandType::PlaybackSeek;
    c.seek.time = tick_at(FrameIndex{f}, 30.0);
    AUREA_CHECK(e.apply_command(c).ok());
}
} // namespace

AUREA_TEST(Gpu, ParentingKeepsModelAndAnimatedLayerInPlace) {
    AUREA_REQUIRE_GPU();
    // Modelo 3D vinculado a um nulo deslocado e girado: a tela não muda.
    {
        const std::string path = gltf_data("Box.glb");
        if (file_exists(path)) {
            Scene3DRig rig(320, 180);
            ModelImport mi;
            mi.path = path;
            auto m = rig.e.import_model(mi);
            auto n = rig.e.add_null(false);
            AUREA_CHECK(m.ok() && n.ok());
            Composition* comp = rig.e.project()->timeline().composition(rig.e.project()->timeline().current());
            Layer* nl = comp->layer(LayerId::unpack(*n));
            nl->transform.position = Vec3{230, 60, 0};
            nl->transform.rotation = Vec3{0, 0, 35};
            nl->transform.scale = Vec3{1.5f, 1.5f, 1};
            const Image8 before = rig.capture(320);
            set_parent(rig.e, *m, *n);
            const u32 d1 = max_diff(before, rig.capture(320));
            set_parent(rig.e, *m, 0);   // soltar volta ao mesmo lugar
            const u32 d2 = max_diff(before, rig.capture(320));
            std::printf("    modelo 3D: vincular diferenca %u, soltar %u\n", d1, d2);
            AUREA_CHECK(d1 <= 3);
            AUREA_CHECK(d2 <= 3);
        }
    }
    // Forma com posição e rotação ANIMADAS: igual em dois instantes.
    {
        Scene3DRig rig(320, 180);
        auto sh = rig.e.add_shape(9);
        auto n = rig.e.add_null(false);
        AUREA_CHECK(sh.ok() && n.ok());
        Composition* comp = rig.e.project()->timeline().composition(rig.e.project()->timeline().current());
        Layer* l = comp->layer(LayerId::unpack(*sh));
        l->transform.scale = Vec3{0.4f, 0.4f, 1};
        Track& px = l->tracks.get_or_create(TrackProperty::PositionX);
        px.set(l->local_time(FrameIndex{0}), 60.0f);
        px.set(l->local_time(FrameIndex{20}), 260.0f);
        Track& rz = l->tracks.get_or_create(TrackProperty::RotationZ);
        rz.set(l->local_time(FrameIndex{0}), 0.0f);
        rz.set(l->local_time(FrameIndex{20}), 90.0f);
        Layer* nl = comp->layer(LayerId::unpack(*n));
        nl->transform.position = Vec3{200, 120, 0};
        nl->transform.rotation = Vec3{0, 0, -20};
        nl->transform.scale = Vec3{0.8f, 0.8f, 1};
        seek_frame(rig.e, 5);
        const Image8 a5 = rig.capture(320);
        seek_frame(rig.e, 15);
        const Image8 a15 = rig.capture(320);
        set_parent(rig.e, *sh, *n);
        seek_frame(rig.e, 5);
        const u32 d5 = max_diff(a5, rig.capture(320));
        seek_frame(rig.e, 15);
        const u32 d15 = max_diff(a15, rig.capture(320));
        std::printf("    forma animada: diferenca q5 %u, q15 %u\n", d5, d15);
        AUREA_CHECK(d5 <= 3);
        AUREA_CHECK(d15 <= 3);
    }
}

AUREA_TEST(Gpu, Scene3DSurvivesSaveAndReopenIdentically) {
    AUREA_REQUIRE_GPU();
    const std::string path = gltf_data("DamagedHelmet.glb");
    if (!file_exists(path)) return;
    Image8 before, after;
    {
        Scene3DRig rig(384, 216);
        ModelImport mi;
        mi.path = path;
        AUREA_CHECK(rig.e.import_model(mi).ok());
        before = rig.capture(384);
        AUREA_CHECK(rig.e.save_project("aurea_teste_3d.aurea").ok());
    }
    {
        Scene3DRig rig(384, 216);
        AUREA_CHECK(rig.e.load_project("aurea_teste_3d.aurea").ok());
        after = rig.capture(384);
    }
    AUREA_CHECK_EQ(before.width, after.width);
    AUREA_CHECK_EQ(before.height, after.height);
    if (before.rgba.size() != after.rgba.size()) return;
    u32 worst = 0;
    for (usize i = 0; i < before.rgba.size(); ++i) worst = std::max<u32>(worst, static_cast<u32>(std::abs(before.rgba[i] - after.rgba[i])));
    AUREA_CHECK_MSG(worst <= 2, "o modelo reaberto nao e o mesmo quadro");
    if (worst > 2) { (void)write_png("reaberto_antes.png", before); (void)write_png("reaberto_depois.png", after); }
}

AUREA_TEST(Gpu, ExpressionOnPositionMovesTheLayer) {
    AUREA_REQUIRE_GPU();
    // Centro de massa dos pixels acesos (a forma branca sobre o preto).
    auto centroid = [](const Image8& img, f32& cx, f32& cy) {
        f64 sx = 0, sy = 0, n = 0;
        for (u32 y = 0; y < img.height; ++y) {
            for (u32 x = 0; x < img.width; ++x) {
                if (img.at(x, y)[0] > 128) { sx += x; sy += y; n += 1; }
            }
        }
        cx = n > 0 ? static_cast<f32>(sx / n) : -1.0f;
        cy = n > 0 ? static_cast<f32>(sy / n) : -1.0f;
        return n;
    };
    Scene3DRig rig(256, 256);
    auto id = rig.e.add_shape(0);   // círculo
    AUREA_CHECK(id.ok());
    if (!id.ok()) return;
    f32 x0 = 0, y0 = 0, x1 = 0, y1 = 0, x2 = 0, y2 = 0;
    AUREA_CHECK(centroid(rig.capture(256), x0, y0) > 100);
    const u32 px = static_cast<u32>(TrackProperty::PositionX);
    const u32 py = static_cast<u32>(TrackProperty::PositionY);
    AUREA_CHECK(rig.e.set_expression(*id, px, kInvalidIndex, 0, "value + 60").ok());
    AUREA_CHECK(rig.e.set_expression(*id, py, kInvalidIndex, 0, "[value[0], value[1] - 40]").ok());
    AUREA_CHECK(centroid(rig.capture(256), x1, y1) > 100);
    AUREA_CHECK_NEAR(x1 - x0, 60.0f, 1.5f);
    AUREA_CHECK_NEAR(y1 - y0, -40.0f, 1.5f);
    // Dependente do tempo: no quadro 15 (0,5 s) a expressão "time*120" desloca 60 px.
    AUREA_CHECK(rig.e.set_expression(*id, px, kInvalidIndex, 0, "value + time * 120").ok());
    Command c;
    c.type = CommandType::PlaybackSeek;
    c.seek.time = TickNs{15 * 1'000'000'000LL / 30};
    AUREA_CHECK(rig.e.apply_command(c).ok());
    AUREA_CHECK(centroid(rig.capture(256), x2, y2) > 100);
    AUREA_CHECK_NEAR(x2 - x0, 60.0f, 1.5f);
    // Desligada: volta ao lugar (Y também desligada).
    AUREA_CHECK(rig.e.set_expression_enabled(*id, px, kInvalidIndex, 0, false));
    AUREA_CHECK(rig.e.set_expression_enabled(*id, py, kInvalidIndex, 0, false));
    f32 x3 = 0, y3 = 0;
    AUREA_CHECK(centroid(rig.capture(256), x3, y3) > 100);
    AUREA_CHECK_NEAR(x3, x0, 1.0f);
    AUREA_CHECK_NEAR(y3, y0, 1.0f);
    std::printf("    centro (%.1f, %.1f) -> expressao (%.1f, %.1f) [esperado +60, -40]; time*120 em 0,5 s: +%.1f px; desligada: (%.1f, %.1f)\n",
                x0, y0, x1, y1, x2 - x0, x3, y3);
}

#include "CameraRegressionScenarios.inl"
#endif // AUREA_TEST_VULKAN

AUREA_TEST(Gpu, TemporalRgbVideoPixelsSurviveSaveAndReopen) {
    AUREA_REQUIRE_GPU();
    SyntheticConfig cfg;
    cfg.pattern = SyntheticPattern::FrameGray;
    cfg.decodeCostUs = 1000;
    SyntheticFactory factory(cfg);
    Engine e;
    EngineConfig ec;
    ec.backend = new vk::Backend();
    ec.backendConfig.enableValidation = false;
    ec.mediaFactory = &factory;
    ec.disableAutosave = true;
    ec.workerCount = 2;
    AUREA_CHECK(e.initialize(ec).ok());
    AUREA_CHECK(e.new_project(64, 36, 30, "Temporal RGB video").ok());
    // A real owned path lets the normal loader validate asset availability.
    const char* mediaPath = "aurea_temporal_rgb_source.fixture";
    if (std::FILE* file = std::fopen(mediaPath, "wb")) { std::fputc(0, file); std::fclose(file); }
    VideoImport input; input.sourcePath = mediaPath; input.displayName = "timing fixture";
    const auto imported = e.import_video(input);
    AUREA_CHECK(imported.ok());
    if (!imported.ok()) { e.shutdown(); std::remove(mediaPath); return; }
    auto capture = [&](i64 frame) {
        Command seek; seek.type = CommandType::PlaybackSeek; seek.seek.time = tick_at(FrameIndex{frame}, 30);
        AUREA_CHECK(e.apply_command(seek).ok());
        std::vector<u8> pixels; u32 w = 0, h = 0;
        AUREA_CHECK(e.capture_frame_rgba(64, pixels, w, h).ok());
        AUREA_CHECK_EQ(w, 64u); AUREA_CHECK_EQ(h, 36u);
        return pixels;
    };
    const auto red = capture(60), green = capture(45), blue = capture(30);
    auto* comp = e.project()->timeline().composition(e.project()->timeline().current());
    auto* layer = comp->layer(LayerId::unpack(*imported));
    EffectInstance effect;
    effect.id = 1; effect.type = e.effects().find_key(effect_keys::kTimeWarpRgb);
    initialize_instance(effect, *e.effects().params(effect.type));
    effect.params[0].constant.v[0] = 0; effect.params[1].constant.v[0] = -15; effect.params[2].constant.v[0] = -30;
    effect.params[3].constant.v[0] = 0; effect.params[4].constant.v[0] = 100;
    layer->effects.push_back(std::move(effect));
    const auto combined = capture(60);
    if (combined.size() == red.size() && combined.size() == green.size() && combined.size() == blue.size()) {
        u32 worst = 0;
        for (usize i = 0; i < combined.size(); i += 4) {
            worst = std::max(worst, static_cast<u32>(std::abs(combined[i] - red[i])));
            worst = std::max(worst, static_cast<u32>(std::abs(combined[i + 1] - green[i + 1])));
            worst = std::max(worst, static_cast<u32>(std::abs(combined[i + 2] - blue[i + 2])));
        }
        AUREA_CHECK(worst <= 2);
    } else AUREA_CHECK(false);
    const char* path = "aurea_temporal_rgb_roundtrip.aurea";
    AUREA_CHECK(e.save_project(path).ok());
    AUREA_CHECK(e.load_project(path).ok());
    AUREA_CHECK(capture(60) == combined);
    e.shutdown();
    std::remove(mediaPath); std::remove(path);
    std::remove("aurea_temporal_rgb_roundtrip.aurea.bak");
}

AUREA_TEST(Gpu, CaptureFrameGivesSrgbThumbnail) {
    Gpu& g = gpu();
    if (!g.ok) return;
    SyntheticConfig cfg;
    cfg.width = 64;
    cfg.height = 36;
    SyntheticFactory factory(cfg);
    Engine e;
    EngineConfig ec;
    ec.backend = new vk::Backend();
    ec.backendConfig.enableValidation = false;
    ec.mediaFactory = &factory;
    ec.disableAutosave = true;
    ec.workerCount = 2;
    AUREA_CHECK(e.initialize(ec).ok());
    AUREA_CHECK(e.new_project(64, 36, 30.0, nullptr).ok());
    VideoImport vi;
    vi.sourcePath = "sintetico";
    vi.displayName = "quadrantes";
    AUREA_CHECK(e.import_video(vi).ok());
    std::vector<u8> rgba;
    u32 w = 0, h = 0;
    AUREA_CHECK(e.capture_frame_rgba(32, rgba, w, h).ok());
    AUREA_CHECK_EQ(w, 32u);
    AUREA_CHECK_EQ(h, 18u);
    auto px = [&](u32 x, u32 y, u32 c) { return static_cast<int>(rgba[(static_cast<usize>(y) * w + x) * 4 + c]); };
    AUREA_CHECK(px(4, 4, 0) > 235 && px(4, 4, 1) < 20 && px(4, 4, 2) < 20);     // vermelho
    AUREA_CHECK(px(28, 14, 0) > 235 && px(28, 14, 1) > 235 && px(28, 14, 2) > 235);   // branco
    AUREA_CHECK_EQ(px(16, 9, 3), 255);
    e.shutdown();
}

// -----------------------------------------------------------------------------
// Motion Tile na GPU — cenários dos testes do Aurea antigo que faltavam.
// -----------------------------------------------------------------------------
namespace {
/// Maior diferença na caixa de uma layer 64×36 centrada em (128,72).
f32 central_copy_error(const FloatImage& a, const FloatImage& b) {
    f32 worst = 0.0f;
    for (u32 y = 56; y < 88; ++y) {
        for (u32 x = 98; x < 158; ++x) {
            for (int c = 0; c < 3; ++c) worst = std::fmax(worst, std::fabs(a.at(x, y)[c] - b.at(x, y)[c]));
        }
    }
    return worst;
}
}

AUREA_TEST(Gpu, MotionTileOutputSizeNeverShrinksTheCentralCopy) {
    // "Largura/altura da saída em 200% não encolhem a cópia".
    AUREA_REQUIRE_GPU();
    Scene s(256, 144);
    const LayerId id = s.image(reference_image(128, 72), 128, 72, 0.5f);
    const FloatImage plain = s.render();
    EffectInstance& mt = s.add_effect(id, effect_keys::kMotionTile);
    mt.params[motion_tile::kOutputWidth].constant.v[0] = 200.0f;
    mt.params[motion_tile::kOutputHeight].constant.v[0] = 200.0f;
    AUREA_CHECK(central_copy_error(plain, s.render()) < 0.01f);
}

AUREA_TEST(Gpu, MotionTileCenterSlidesTheGridWithoutResizing) {
    // "Centro X desliza a grade, sem mexer no tamanho": com o centro deslocado
    // meio ladrilho, a imagem é a mesma deslocada — o período não muda.
    AUREA_REQUIRE_GPU();
    Scene s(256, 144);
    const LayerId id = s.image(reference_image(256, 144), 128, 72);
    EffectInstance& mt = s.add_effect(id, effect_keys::kMotionTile);
    mt.params[motion_tile::kTileWidth].constant.v[0] = 50.0f;
    mt.params[motion_tile::kTileHeight].constant.v[0] = 50.0f;
    const FloatImage base = s.render();
    mt.params[motion_tile::kCenter].constant.v[0] = 0.75f;   // +1/4 da layer = meio ladrilho
    const FloatImage slid = s.render();
    f32 worstShift = 0.0f, worstPeriod = 0.0f;
    for (u32 y = 10; y < 60; y += 3) {
        for (u32 x = 10; x < 118; x += 3) {
            for (int c = 0; c < 3; ++c) {
                worstShift = std::fmax(worstShift, std::fabs(slid.at(x + 64, y)[c] - base.at(x, y)[c]));
                worstPeriod = std::fmax(worstPeriod, std::fabs(slid.at(x, y)[c] - slid.at(x + 128, y)[c]));
            }
        }
    }
    AUREA_CHECK(worstShift < 0.02f);
    AUREA_CHECK(worstPeriod < 0.01f);
}

AUREA_TEST(Gpu, MotionTileAt200PercentDrawsADoubleTile) {
    // "Mosaico em 200% desenha um ladrilho do DOBRO": a imagem da layer ocupa o
    // dobro — o centro dela fica no mesmo lugar e a borda vai para o dobro.
    AUREA_REQUIRE_GPU();
    Scene s(256, 144);
    const LayerId id = s.image(reference_image(64, 36), 128, 72);
    EffectInstance& mt = s.add_effect(id, effect_keys::kMotionTile);
    mt.params[motion_tile::kTileWidth].constant.v[0] = 200.0f;
    mt.params[motion_tile::kTileHeight].constant.v[0] = 200.0f;
    mt.params[motion_tile::kOutputWidth].constant.v[0] = 400.0f;
    mt.params[motion_tile::kOutputHeight].constant.v[0] = 400.0f;
    const FloatImage img = s.render();
    // Na referência, o vermelho vai de 0 a 1 na largura da imagem. Num ladrilho
    // de 128 px (o dobro de 64) centrado em x = 128, o pixel x = 164 é a fonte
    // em u ≈ 0,78 (vermelho sRGB ≈ 199 → linear ≈ 0,57). Com o ladrilho de
    // 64 px ele cairia no começo do vizinho (u ≈ 0,06 → quase preto). O x = 160
    // foi evitado de propósito: é uma linha escura da grade da referência.
    const f32 r = img.at(164, 60)[0];
    AUREA_CHECK(r > 0.40f && r < 0.75f);
}

AUREA_TEST(Gpu, MotionTileLeavesNoHoleInAnyCombination) {
    // "Nada de borda nem de buraco em nenhuma combinação": a layer encolhida
    // e girada com qualquer ladrilho/espelho cobre o quadro inteiro.
    AUREA_REQUIRE_GPU();
    const f32 tiles[] = {10.0f, 37.0f, 100.0f};
    const f32 scales[] = {0.2f, 0.5f};
    const f32 rotations[] = {0.0f, 30.0f, 90.0f};
    u32 holes = 0, cases = 0;
    for (f32 tile : tiles) {
        for (f32 scale : scales) {
            for (f32 rot : rotations) {
                for (int mirror = 0; mirror < 2; ++mirror) {
                    Scene s(160, 90);
                    const LayerId id = s.image(uniform_image(64, 36, 220, 220, 220), 80, 45, scale);
                    s.comp->layer(id)->transform.rotation.z = rot;
                    EffectInstance& mt = s.add_effect(id, effect_keys::kMotionTile);
                    mt.params[motion_tile::kTileWidth].constant.v[0] = tile;
                    mt.params[motion_tile::kTileHeight].constant.v[0] = tile;
                    mt.params[motion_tile::kMirror].constant.v[0] = static_cast<f32>(mirror);
                    const FloatImage img = s.render();
                    ++cases;
                    for (u32 y = 0; y < 90; y += 2) {
                        for (u32 x = 0; x < 160; x += 2) {
                            if (img.at(x, y)[3] < 0.99f) { ++holes; break; }
                        }
                    }
                }
            }
        }
    }
    AUREA_CHECK_EQ(cases, 36u);
    AUREA_CHECK_EQ(holes, 0u);
}

AUREA_TEST(Gpu, MotionTileTinyAndDistantLayersStillCoverTheFrame) {
    // A antiga caixa de 24x cortava a parede em zooms pequenos e pans longos.
    AUREA_REQUIRE_GPU();
    for (f32 scale : {0.01f, 0.03f, 0.5f}) {
        for (f32 x : {80.0f, -2000.0f}) {
            Scene s(160, 90);
            const LayerId id = s.image(uniform_image(64, 36, 220, 220, 220), x, 45, scale);
            auto& effect = s.add_effect(id, effect_keys::kMotionTile);
            effect.params[motion_tile::kMirror].constant = ParamValue::boolean(true);
            effect.params[motion_tile::kScale].constant = ParamValue::scalar(75.0f);
            const FloatImage image = s.render();
            for (u32 y = 0; y < image.height; y += 2) {
                for (u32 xx = 0; xx < image.width; xx += 2) {
                    AUREA_CHECK(image.at(xx, y)[3] > 0.99f);
                    AUREA_CHECK(image.at(xx, y)[0] > 0.65f);
                }
            }
        }
    }
}

namespace {
/// Pixels do quadro (de 2 em 2) sem cobertura plena ou fora do cinza
/// uniforme: com uma parede de ladrilhos de uma cor só, qualquer borda
/// transparente que um efeito puxe aparece aqui.
struct WallHoles { u32 holes = 0; f32 minAlpha = 1.0f; f32 worst = 0.0f; f32 darkest = 1e9f; };
WallHoles wall_holes(const FloatImage& img, f32 want) {
    WallHoles r;
    for (u32 y = 0; y < img.height; y += 2) {
        for (u32 x = 0; x < img.width; x += 2) {
            const f32* v = img.at(x, y);
            r.minAlpha = std::fmin(r.minAlpha, v[3]);
            r.darkest = std::fmin(r.darkest, v[0]);
            r.worst = std::fmax(r.worst, std::fabs(v[0] - want));
            if (v[3] < 0.99f || std::fabs(v[0] - want) > 0.02f) {
                ++r.holes;
            }
        }
    }
    return r;
}
} // namespace

AUREA_TEST(Gpu, MotionTileFeedsLaterEffectsWithoutBlackEdges) {
    // "Os efeitos depois do Motion Tile passam da borda e deixam preto": a
    // parede é infinita — desfoque, brilho, Transform, Oscilar e distorção
    // depois dela leem ladrilho, nunca transparente, nem na borda do quadro.
    AUREA_REQUIRE_GPU();
    const f32 want = srgb_decode(200.0f / 255.0f);
    struct Case { const char* name; int kind; };
    const Case cases[] = {
        {"desfoque", 0}, {"transform dobrado", 1}, {"transform + desfoque", 2},
        {"oscilar", 3}, {"onda", 4}, {"desfoque antes", 5}, {"brilho", 6},
    };
    for (const Case& c : cases) {
        for (int mirror = 0; mirror < 2; ++mirror) {
            Scene s(160, 90);
            const LayerId id = s.image(uniform_image(64, 36, 200, 200, 200), 80, 45, 0.5f);
            s.comp->layer(id)->transform.rotation.z = 20.0f;
            if (c.kind == 5) {
                EffectInstance& b = s.add_effect(id, effect_keys::kGaussianBlur);
                b.params[0].constant.v[0] = 6.0f;
            }
            EffectInstance& mt = s.add_effect(id, effect_keys::kMotionTile);
            mt.params[motion_tile::kMirror].constant.v[0] = static_cast<f32>(mirror);
            if (c.kind == 0 || c.kind == 2) {
                // O Transform (não dobrado, seguido de desfoque) empurra a parede.
                if (c.kind == 2) {
                    EffectInstance& t = s.add_effect(id, effect_keys::kTransform);
                    t.params[1].constant = ParamValue::vec2(0.9f, 0.1f);      // posição
                    t.params[2].constant = ParamValue::vec2(60.0f, 60.0f);    // escala
                    t.params[3].constant.v[0] = 25.0f;                        // giro
                }
                EffectInstance& b = s.add_effect(id, effect_keys::kGaussianBlur);
                b.params[0].constant.v[0] = 25.0f;
            } else if (c.kind == 1) {
                EffectInstance& t = s.add_effect(id, effect_keys::kTransform);
                t.params[1].constant = ParamValue::vec2(1.2f, -0.3f);
                t.params[2].constant = ParamValue::vec2(40.0f, 40.0f);
                t.params[3].constant.v[0] = -35.0f;
            } else if (c.kind == 3) {
                EffectInstance& o = s.add_effect(id, effect_keys::kOscillate);
                o.params[1].constant.v[0] = 120.0f;   // amplitude
                o.params[3].constant.v[0] = 90.0f;    // no pico já no quadro 0
                o.params[4].constant.v[0] = 30.0f;    // giro
            } else if (c.kind == 4) {
                EffectInstance& w = s.add_effect(id, effect_keys::kWaveWarp);
                w.params[0].constant.v[0] = 40.0f;   // altura da onda
            } else if (c.kind == 6) {
                s.add_effect(id, effect_keys::kGlow);
            }
            const FloatImage img = s.render();
            const WallHoles h = wall_holes(img, want);
            if (c.kind == 5) {
                // Desfoque ANTES: a emenda fica macia (a borda da layer foi
                // desfocada contra o vazio), mas nunca um vão transparente.
                std::printf("    motion tile + %s (espelho %d): mais escuro %.3f (cheio %.3f)\n", c.name, mirror, h.darkest, want);
                // (A cena compõe sobre preto opaco: falta de cobertura aparece
                // como cor escura, não como alfa.)
                AUREA_CHECK_MSG(h.darkest > 0.3f * want, c.name);
            } else if (c.kind == 6) {
                // O brilho clareia a cor (é o efeito); escurecer seria o vazio.
                AUREA_CHECK_MSG(h.darkest > want - 0.02f, c.name);
            } else {
                if (h.holes) std::printf("    motion tile + %s (espelho %d): %u furos, alfa minimo %.3f, pior %.3f\n",
                                         c.name, mirror, h.holes, h.minAlpha, h.worst);
                AUREA_CHECK_MSG(h.holes == 0u, c.name);
            }
        }
    }
}

#include "MotionTileChainsGpu.inl"
#include "EffectGeometryGpu.inl"

AUREA_TEST(Gpu, MotionTileUnderAShrinkingTransformIsNotIdentity) {
    // A layer cobre o quadro (Motion Tile a 100% seria neutro), mas o
    // Transform DEPOIS dele a reduz a 30%: a parede tem de cobrir o quadro.
    AUREA_REQUIRE_GPU();
    Scene s(160, 90);
    const LayerId id = s.image(uniform_image(160, 90, 200, 200, 200), 80, 45);
    s.add_effect(id, effect_keys::kMotionTile);
    EffectInstance& t = s.add_effect(id, effect_keys::kTransform);
    t.params[2].constant = ParamValue::vec2(30.0f, 30.0f);
    const WallHoles h = wall_holes(s.render(), srgb_decode(200.0f / 255.0f));
    AUREA_CHECK_EQ(h.holes, 0u);
}

// -----------------------------------------------------------------------------
// Motion Tile contra a conta do shader do app antigo, transcrita em CPU.
// -----------------------------------------------------------------------------
namespace {

/// A conta do app antigo, escrita à parte do motor: ponto 0..1 da layer que o
/// ponto "local" (0..1 da layer) mostra, já com a trava de meio texel.
struct OldAppTile {
    Vec2 centre{0.5f, 0.5f};
    Vec2 tile{1.0f, 1.0f};
    f32  phaseDegrees = 0.0f;
    bool horizontalShift = false;
    bool mirror = false;
    Vec2 lookup(Vec2 local, Vec2 inset) const {
        const f32 tx = std::fmax(tile.x, 1e-4f), ty = std::fmax(tile.y, 1e-4f);
        f32 px = (local.x - centre.x) / tx, py = (local.y - centre.y) / ty;
        const f32 phase = phaseDegrees / 360.0f;
        if (horizontalShift) py += phase * std::floor(px + 0.5f);
        else                 px += phase * std::floor(py + 0.5f);
        const f32 cx = std::floor(px + 0.5f), cy = std::floor(py + 0.5f);
        f32 fx = px - cx, fy = py - cy;
        if (mirror) {
            if (std::fmod(std::fabs(cx), 2.0f) >= 0.5f) fx = -fx;
            if (std::fmod(std::fabs(cy), 2.0f) >= 0.5f) fy = -fy;
        }
        return Vec2{std::clamp(0.5f + fx, inset.x, 1.0f - inset.x), std::clamp(0.5f + fy, inset.y, 1.0f - inset.y)};
    }
};

/// Degradês suaves (o filtro linear da GPU e o da CPU concordam).
ImagePixels smooth_image(u32 w, u32 h) {
    ImagePixels px = uniform_image(w, h, 0, 0, 0);
    for (u32 y = 0; y < h; ++y) {
        for (u32 x = 0; x < w; ++x) {
            u8* p = &px.rgba[(static_cast<usize>(y) * w + x) * 4];
            p[0] = static_cast<u8>(20 + x * 215 / (w - 1));
            p[1] = static_cast<u8>(20 + y * 215 / (h - 1));
            p[2] = static_cast<u8>(235 - (x + y) * 215 / (w + h - 2));
        }
    }
    return px;
}

/// Amostra bilinear (linear, borda presa) da imagem sRGB em "uv".
Vec4 bilinear(const ImagePixels& img, Vec2 uv) {
    const f32 fx = uv.x * img.width - 0.5f, fy = uv.y * img.height - 0.5f;
    const i32 x0 = static_cast<i32>(std::floor(fx)), y0 = static_cast<i32>(std::floor(fy));
    const f32 ax = fx - x0, ay = fy - y0;
    auto texel = [&](i32 x, i32 y) {
        x = std::clamp(x, 0, static_cast<i32>(img.width) - 1);
        y = std::clamp(y, 0, static_cast<i32>(img.height) - 1);
        const u8* p = &img.rgba[(static_cast<usize>(y) * img.width + static_cast<usize>(x)) * 4];
        return Vec4{srgb_decode(p[0] / 255.0f), srgb_decode(p[1] / 255.0f), srgb_decode(p[2] / 255.0f), 1.0f};
    };
    const Vec4 a = texel(x0, y0), b = texel(x0 + 1, y0), c = texel(x0, y0 + 1), d = texel(x0 + 1, y0 + 1);
    auto mix = [](Vec4 u, Vec4 v, f32 t) {
        return Vec4{u.x + (v.x - u.x) * t, u.y + (v.y - u.y) * t, u.z + (v.z - u.z) * t, 1.0f};
    };
    return mix(mix(a, b, ax), mix(c, d, ax), ay);
}

struct TileMatch { f32 worst = 0.0f; f64 sum = 0.0; u32 compared = 0, black = 0; };

/// Compara o quadro com a conta de referência, pixel a pixel. A layer está em
/// 1:1 com o canto em (x0, y0). "window" = meia janela de saída no quadro (ou
/// >= 1 = sem corte). Pixels numa emenda (vizinhos a mais de 2 texels) e na
/// borda da janela ficam de fora: ali um arredondamento decide o ladrilho.
template <class Lookup>
TileMatch compare_tiles(const FloatImage& img, const ImagePixels& src, f32 x0, f32 y0, Vec2 window, Lookup lookup) {
    TileMatch m;
    const Vec2 inset{0.5f / src.width, 0.5f / src.height};
    const f32 sw = static_cast<f32>(src.width), sh = static_cast<f32>(src.height);
    for (u32 y = 0; y < img.height; ++y) {
        for (u32 x = 0; x < img.width; ++x) {
            const f32 cu = (x + 0.5f) / img.width - 0.5f, cv = (y + 0.5f) / img.height - 0.5f;
            const f32 ex = window.x - std::fabs(cu), ey = window.y - std::fabs(cv);
            if (std::fabs(ex) * img.width < 1.5f || std::fabs(ey) * img.height < 1.5f) continue;
            const Vec4 got = img.v(x, y);
            if (ex < 0.0f || ey < 0.0f) {
                const f32 e = std::fmax(got.x, std::fmax(got.y, got.z));
                m.worst = std::fmax(m.worst, e);
                m.sum += e;
                ++m.compared;
                ++m.black;
                continue;
            }
            const Vec2 local{(x + 0.5f - x0) / sw, (y + 0.5f - y0) / sh};
            const Vec2 at = lookup(local, inset);
            bool seam = false;
            for (Vec2 d : {Vec2{0.5f, 0}, Vec2{-0.5f, 0}, Vec2{0, 0.5f}, Vec2{0, -0.5f}}) {
                const Vec2 n = lookup(Vec2{local.x + d.x / sw, local.y + d.y / sh}, inset);
                if (std::fabs(n.x - at.x) * sw > 2.0f || std::fabs(n.y - at.y) * sh > 2.0f) seam = true;
            }
            if (seam) continue;
            const Vec4 want = bilinear(src, at);
            const f32 e = std::fmax(std::fabs(got.x - want.x), std::fmax(std::fabs(got.y - want.y), std::fabs(got.z - want.z)));
            m.worst = std::fmax(m.worst, e);
            m.sum += e;
            ++m.compared;
        }
    }
    return m;
}

} // namespace

AUREA_TEST(Gpu, MotionTileMatchesTheOldAppShaderMath) {
    // O efeito novo, pixel a pixel, contra a conta do shader do app antigo:
    // ladrilho, centro, fase nos dois sentidos, espelho e a janela de saída.
    AUREA_REQUIRE_GPU();
    struct Case { f32 tw, th, cx, cy, phase; bool horizontal, mirror; f32 ow, oh; };
    const Case cases[] = {
        {34, 34, 0.50f, 0.50f, 0, false, true, 100, 100},     // a miniatura: 34% espelhado
        {60, 45, 0.30f, 0.60f, 90, false, false, 100, 100},   // escada em X
        {50, 70, 0.50f, 0.50f, -120, true, true, 100, 100},   // fase por coluna, espelhada
        {40, 40, 0.55f, 0.45f, 180, false, true, 70, 60},     // tijolo numa janela 70% x 60%
        {150, 150, 0.50f, 0.50f, 0, false, false, 100, 100},  // ladrilho maior que a layer
    };
    const u32 W = 192, H = 108;
    const ImagePixels src = smooth_image(W, H);
    u32 index = 0;
    for (const Case& c : cases) {
        Scene s(W, H);
        const LayerId id = s.image(src, W * 0.5f, H * 0.5f);
        EffectInstance& mt = s.add_effect(id, effect_keys::kMotionTile);
        mt.params[motion_tile::kCenter].constant.v[0] = c.cx;
        mt.params[motion_tile::kCenter].constant.v[1] = c.cy;
        mt.params[motion_tile::kTileWidth].constant.v[0] = c.tw;
        mt.params[motion_tile::kTileHeight].constant.v[0] = c.th;
        mt.params[motion_tile::kPhase].constant.v[0] = c.phase;
        mt.params[motion_tile::kHorizontalPhase].constant = ParamValue::boolean(c.horizontal);
        mt.params[motion_tile::kMirror].constant = ParamValue::boolean(c.mirror);
        mt.params[motion_tile::kOutputWidth].constant.v[0] = c.ow;
        mt.params[motion_tile::kOutputHeight].constant.v[0] = c.oh;
        OldAppTile ref;
        ref.centre = Vec2{c.cx, c.cy};
        ref.tile = Vec2{c.tw / 100.0f, c.th / 100.0f};
        ref.phaseDegrees = c.phase;
        ref.horizontalShift = c.horizontal;
        ref.mirror = c.mirror;
        const Vec2 window{c.ow >= 100 ? 10.0f : c.ow / 200.0f, c.oh >= 100 ? 10.0f : c.oh / 200.0f};
        const TileMatch m = compare_tiles(s.render(), src, 0.0f, 0.0f, window,
                                          [&](Vec2 l, Vec2 inset) { return ref.lookup(l, inset); });
        const f64 mean = m.compared ? m.sum / m.compared : 1.0;
        if (m.worst >= 0.02f || mean >= 0.004) {
            std::printf("\n    caso %u: pior %.4f, media %.5f em %u pixels\n", index, m.worst, mean, m.compared);
        }
        AUREA_CHECK(m.compared > W * H / 2);
        AUREA_CHECK(m.worst < 0.02f);
        AUREA_CHECK(mean < 0.004);
        if (c.ow < 100) AUREA_CHECK(m.black > 1000);
        ++index;
    }
}

AUREA_TEST(Gpu, MotionTileOldProjectRendersAsBefore) {
    // Um Motion Tile gravado na disposição anterior (9 slots: saída 300% que
    // só ampliava, colunas alternadas descendo meio ladrilho) abre convertido
    // e desenha o mesmo tijolo, cobrindo o quadro inteiro.
    AUREA_REQUIRE_GPU();
    const u32 W = 128, H = 72;
    const ImagePixels src = smooth_image(W, H);
    Scene s(256, 144);
    const LayerId id = s.image(src, 128, 72);
    EffectInstance& mt = s.add_effect(id, effect_keys::kMotionTile);
    mt.params.resize(motion_tile::kLegacyParamCount);
    mt.params[motion_tile::kTileWidth].constant.v[0] = 50.0f;
    mt.params[motion_tile::kTileHeight].constant.v[0] = 50.0f;
    mt.params[motion_tile::kOutputWidth].constant.v[0] = 300.0f;
    mt.params[motion_tile::kOutputHeight].constant.v[0] = 300.0f;
    mt.params[motion_tile::kPhase].constant.v[0] = 180.0f;
    AUREA_CHECK(motion_tile::upgrade_legacy_layout(*s.comp->layer(id), mt));
    const FloatImage img = s.render();
    // A conta ANTERIOR do Aurea, na mão: q = (p - centro)/ladrilho + 0,5; as
    // colunas ímpares descem a fase; o ladrilho mostra fract(q).
    auto before = [](Vec2 local, Vec2 inset) {
        f32 qx = (local.x - 0.5f) / 0.5f + 0.5f, qy = (local.y - 0.5f) / 0.5f + 0.5f;
        qy -= std::fmod(std::floor(qx) + 1000.0f, 2.0f) * 0.5f;
        return Vec2{std::clamp(qx - std::floor(qx), inset.x, 1.0f - inset.x),
                    std::clamp(qy - std::floor(qy), inset.y, 1.0f - inset.y)};
    };
    const TileMatch m = compare_tiles(img, src, 64.0f, 36.0f, Vec2{10.0f, 10.0f}, before);
    const f64 mean = m.compared ? m.sum / m.compared : 1.0;
    AUREA_CHECK(m.compared > 256u * 144u / 2u);
    AUREA_CHECK(m.worst < 0.02f);
    AUREA_CHECK(mean < 0.004);
}

// -----------------------------------------------------------------------------
// Export — o mesmo renderer do preview até os planos NV12 que o encoder recebe.
// -----------------------------------------------------------------------------
namespace {

/// Sink de teste: guarda os quadros e registra a ordem das chamadas.
struct CapturedExport {
    VideoStreamConfig video{};
    bool hasAudio = false;
    AudioStreamConfig audio{};
    std::vector<i16> pcm;
    std::vector<i64> audioPts;
    std::vector<u32> audioFrames;
    bool opened = false, finished = false, aborted = false;
    std::vector<i64> pts;
    std::vector<std::vector<u8>> y, uv;
};

class CaptureSink final : public ExportSink {
public:
    CaptureSink(CapturedExport* out, u32 delayMs) : out_(out), delayMs_(delayMs) {}
    Status open(const char* path, const VideoStreamConfig& v, const AudioStreamConfig* a) noexcept override {
        out_->video = v;
        out_->hasAudio = a != nullptr;
        if (a) out_->audio = *a;
        out_->opened = true;
        return proof_.open(path, v, a);
    }
    Status write_video(const u8* y, u32 yStride, const u8* uv, u32 uvStride, i64 ptsUs) noexcept override {
        const u32 w = out_->video.width, h = out_->video.height;
        std::vector<u8> yy(static_cast<usize>(w) * h), cc(static_cast<usize>(w) * (h / 2));
        for (u32 r = 0; r < h; ++r) std::memcpy(&yy[static_cast<usize>(r) * w], y + static_cast<usize>(r) * yStride, w);
        for (u32 r = 0; r < h / 2; ++r) std::memcpy(&cc[static_cast<usize>(r) * w], uv + static_cast<usize>(r) * uvStride, w);
        out_->y.push_back(std::move(yy));
        out_->uv.push_back(std::move(cc));
        out_->pts.push_back(ptsUs);
        proof_.picture(y, yStride, uv, uvStride, ptsUs);
        if (delayMs_) std::this_thread::sleep_for(std::chrono::milliseconds(delayMs_));
        return OkStatus;
    }
    Status write_audio(const i16* pcm, u32 frames, i64 ptsUs) noexcept override {
        out_->pcm.insert(out_->pcm.end(), pcm, pcm + static_cast<usize>(frames) * out_->audio.channels);
        out_->audioPts.push_back(ptsUs);
        out_->audioFrames.push_back(frames);
        proof_.pcm(pcm, frames, ptsUs);
        return OkStatus;
    }
    Status finish() noexcept override { const auto status = proof_.finish(); out_->finished = status.ok(); return status; }
    Status validate_output(const ExportOutputValidation& expected) noexcept override { return proof_.validate(expected); }
    void abort() noexcept override { out_->aborted = true; }
private:
    CapturedExport* out_;
    u32 delayMs_;
    CapturedExportProof proof_;
};

struct SinkCtx { CapturedExport* out; u32 delayMs; };

std::unique_ptr<ExportSink> make_capture_sink(void* user) {
    auto* c = static_cast<SinkCtx*>(user);
    return std::make_unique<CaptureSink>(c->out, c->delayMs);
}

bool wait_export(Engine& e, int timeoutMs = 20000) {
    for (int i = 0; i < timeoutMs / 5; ++i) {
        if (e.export_progress().finished) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    return false;
}

void set_duration(Engine& e, i64 frames) {
    Command c;
    c.type = CommandType::CompositionSetDuration;
    c.comp_duration.comp = e.project()->timeline().current();
    c.comp_duration.duration = FrameIndex{frames};
    AUREA_CHECK(e.apply_command(c).ok());
}

/// Motor com Vulkan de verdade, vídeo sintético e o sink de captura.
struct ExportRig {
    SyntheticFactory factory;
    CapturedExport cap;
    SinkCtx sc;
    Engine e;
    ExportRig(const SyntheticConfig& cfg, u32 delayMs) : factory(cfg), sc{&cap, delayMs} {
        EngineConfig ec;
        ec.backend = new vk::Backend();
        ec.backendConfig.enableValidation = false;
        ec.mediaFactory = &factory;
        ec.exportSinkFactory = &make_capture_sink;
        ec.exportSinkContext = &sc;
        ec.disableAutosave = true;
        ec.workerCount = 2;
        AUREA_CHECK(e.initialize(ec).ok());
        AUREA_CHECK(e.new_project(cfg.width, cfg.height, 30.0, nullptr).ok());
        VideoImport vi;
        vi.sourcePath = "sintetico";
        vi.displayName = "sintetico";
        AUREA_CHECK(e.import_video(vi).ok());
    }
    ~ExportRig() { e.shutdown(); }
};

} // namespace

AUREA_TEST(Gpu, Regression2133ExportFiveSecondTextDoesNotWriteThirtyFourSeconds) {
    AUREA_REQUIRE_GPU();
    for (int mode = 0; mode < 3; ++mode) {
        SyntheticConfig cfg; cfg.width = 64; cfg.height = 36;
        ExportRig rig(cfg, 0);
        auto* comp = rig.e.project()->timeline().composition(rig.e.project()->timeline().current());
        while (comp->order().size()) AUREA_CHECK(comp->remove_layer(comp->order().at(0)));
        const auto text = rig.e.add_text("AUREA");
        AUREA_CHECK(text.ok()); if (!text.ok()) return;
        comp->layer(LayerId::unpack(*text))->end = FrameIndex{150};
        set_duration(rig.e, 1020);
        ExportSettings s; s.height = 36; s.dither = false;
        s.trimToContent = mode != 1; s.fps = mode == 0 ? 30 : mode == 1 ? 6 : 24;
        const u32 frames = mode == 0 ? 150 : mode == 1 ? 204 : 120;
        AUREA_CHECK(rig.e.start_export(s, "unused-duration.mp4").ok());
        AUREA_CHECK(wait_export(rig.e));
        AUREA_CHECK_EQ(rig.e.export_progress().result, Errc::Ok);
        AUREA_CHECK_EQ(rig.e.export_progress().framesTotal, frames);
        AUREA_CHECK_EQ(rig.cap.pts.size(), usize{frames});
        AUREA_CHECK(rig.cap.finished && !rig.cap.aborted);
        if (!rig.cap.pts.empty()) {
            AUREA_CHECK_EQ(rig.cap.pts.front(), i64{0});
            AUREA_CHECK_NEAR(rig.cap.pts.back() / 1e6 + 1 / s.fps, mode == 1 ? 34.0 : 5.0, 1e-5);
        }
        AUREA_CHECK_EQ(comp->duration().value, i64{1020});
    }
}

AUREA_TEST(Gpu, RepeatedProjectResizeKeepsVideoInsideExport) {
    if (!gpu().ok) return;
    SyntheticConfig cfg; cfg.width = 64; cfg.height = 36;
    ExportRig rig(cfg, 0);
    set_duration(rig.e, 4);
    for (u32 multiplier : {2u, 1u, 4u, 1u}) {
        Command resize; resize.type = CommandType::CompositionSetSize;
        resize.comp_size.comp = rig.e.project()->timeline().current();
        resize.comp_size.width = 64 * multiplier; resize.comp_size.height = 36 * multiplier;
        AUREA_CHECK(rig.e.apply_command(resize).ok());
        std::vector<u8> rgba; u32 w = 0, h = 0;
        AUREA_CHECK(rig.e.capture_frame_rgba(64 * multiplier, rgba, w, h).ok());
        AUREA_CHECK_EQ(w, 64 * multiplier);
        AUREA_CHECK_EQ(h, 36 * multiplier);
    }
    ExportSettings settings; settings.height = 36; settings.fps = 0; settings.dither = false;
    AUREA_CHECK(rig.e.start_export(settings, "unused-resize.mp4").ok());
    AUREA_CHECK(wait_export(rig.e));
    AUREA_CHECK_EQ(rig.e.export_progress().result, Errc::Ok);
    AUREA_CHECK_EQ(rig.cap.y.size(), static_cast<usize>(4));
    if (rig.cap.y.size() < 4) return;
    AUREA_CHECK(std::abs(static_cast<int>(rig.cap.y[3][4 * 64 + 4]) - 63) <= 2);
    AUREA_CHECK(std::abs(static_cast<int>(rig.cap.y[3][30 * 64 + 60]) - 235) <= 2);
}

#include "NormalCompositeGpu.inl"

AUREA_TEST(Gpu, ExportWritesBt709LimitedNv12WithExactTimestamps) {
    Gpu& g = gpu();
    if (!g.ok) return;
    SyntheticConfig cfg;
    cfg.width = 64;
    cfg.height = 36;
    ExportRig rig(cfg, 0);
    set_duration(rig.e, 6);

    ExportSettings s;
    s.height = 36;          // lado menor = o da composição
    s.fps = 0.0;            // o da composição
    s.dither = false;       // códigos exatos
    AUREA_CHECK(rig.e.start_export(s, "nao-usado.mp4").ok());
    AUREA_CHECK(wait_export(rig.e));
    const Engine::ExportProgress p = rig.e.export_progress();
    AUREA_CHECK_EQ(p.result, Errc::Ok);
    AUREA_CHECK_EQ(p.framesDone, 6u);
    const CapturedExport& cap = rig.cap;
    AUREA_CHECK(cap.opened && cap.finished && !cap.aborted);
    AUREA_CHECK_EQ(cap.video.width, 64u);
    AUREA_CHECK_EQ(cap.video.height, 36u);
    AUREA_CHECK_EQ(cap.y.size(), static_cast<usize>(6));
    for (usize i = 0; i < cap.pts.size(); ++i) {
        AUREA_CHECK_EQ(cap.pts[i], static_cast<i64>(std::llround(static_cast<f64>(i) * 1e6 / 30.0)));
    }
    if (cap.y.size() < 4) return;
    // Vermelho (canto superior esquerdo) e branco (inferior direito) em BT.709
    // limitado: Y 63/235, Cb 102/128, Cr 240/128. ±2 pela ida e volta 8 bits.
    auto near = [](int v, int want) { return std::abs(v - want) <= 2; };
    const std::vector<u8>& Y = cap.y[3];
    const std::vector<u8>& C = cap.uv[3];
    AUREA_CHECK(near(Y[4 * 64 + 4], 63));
    AUREA_CHECK(near(C[2 * 64 + 2 * 2 + 0], 102));
    AUREA_CHECK(near(C[2 * 64 + 2 * 2 + 1], 240));
    AUREA_CHECK(near(Y[30 * 64 + 60], 235));
    AUREA_CHECK(near(C[15 * 64 + 30 * 2 + 0], 128));
    AUREA_CHECK(near(C[15 * 64 + 30 * 2 + 1], 128));
}

AUREA_TEST(Gpu, ExportMixesTheTimelineAudioSampleExact) {
    Gpu& g = gpu();
    if (!g.ok) return;
    SyntheticConfig cfg;
    cfg.width = 64;
    cfg.height = 36;
    cfg.audioRate = 44100;          // reamostrado para 48 kHz no caminho
    cfg.audioChannels = 2;
    cfg.audioSeconds = 10.0;
    ExportRig rig(cfg, 0);
    set_duration(rig.e, 45);        // 1,5 s a 30 fps
    ExportSettings s;
    s.height = 36;
    s.dither = false;
    AUREA_CHECK(rig.e.start_export(s, "nao-usado.mp4").ok());
    AUREA_CHECK(wait_export(rig.e));
    AUREA_CHECK_EQ(rig.e.export_progress().result, Errc::Ok);
    const CapturedExport& cap = rig.cap;
    AUREA_CHECK(cap.hasAudio);
    AUREA_CHECK_EQ(cap.audio.sampleRate, 48000u);
    AUREA_CHECK_EQ(cap.audio.channels, 2u);
    // Exatamente 1,5 s de som, em trechos contíguos (pts = amostras já escritas).
    AUREA_CHECK_EQ(cap.pcm.size(), static_cast<usize>(72000 * 2));
    i64 written = 0;
    for (usize i = 0; i < cap.audioPts.size(); ++i) {
        AUREA_CHECK_EQ(cap.audioPts[i], audio::sample_to_ns(written) / 1000);
        written += cap.audioFrames[i];
    }
    // Conteúdo: a senoide da fonte na amostra 30000 (0,625 s), em 16 bits.
    const f64 t = 30000.0 / 48000.0;
    const f32 wantL = synthetic_audio_value(cfg, 0, t), wantR = synthetic_audio_value(cfg, 1, t);
    AUREA_CHECK_NEAR(cap.pcm[2 * 30000] / 32767.0, wantL, 2e-4);
    AUREA_CHECK_NEAR(cap.pcm[2 * 30000 + 1] / 32767.0, wantR, 2e-4);

    // Sem som na timeline (mudo): o arquivo sai só com vídeo.
    ExportRig silent(cfg, 0);
    set_duration(silent.e, 10);
    const Composition* comp = silent.e.project()->timeline().composition(silent.e.project()->timeline().current());
    LayerId only{};
    comp->layers().for_each([&](LayerId id, const Layer&) { only = id; });
    Command m;
    m.type = CommandType::AudioSetMuted;
    m.audio_flag.layer = only;
    m.audio_flag.flag = true;
    AUREA_CHECK(silent.e.apply_command(m).ok());
    AUREA_CHECK(silent.e.start_export(s, "nao-usado.mp4").ok());
    AUREA_CHECK(wait_export(silent.e));
    AUREA_CHECK(!silent.cap.hasAudio && silent.cap.pcm.empty());
}

namespace {

/// Uma linha por camada com o TIPO e os dados que a distinguem — comparar o
/// vetor antes e depois de reabrir é comparar o projeto inteiro. Se um campo
/// sai do lugar no streaming (escrita e leitura fora de sincronia), a linha
/// muda ou o `kind` deixa de bater: é assim que um Texto 3D "vira partícula".
std::vector<std::string> dump_layers(Engine& e) {
    std::vector<std::string> out;
    const Composition* c = e.project()->timeline().composition(e.project()->timeline().current());
    if (!c) return out;
    char buf[768];
    for (u32 i = 0; i < c->order().size(); ++i) {
        const Layer* l = c->layer(c->order().at(i));
        if (!l) continue;
        std::string recipe;
        if (const Asset* a = e.project()->asset(l->model.scene)) {
            scene3d::Text3DSpec spec;
            if (scene3d::decode_text3d(a->sourcePath, spec)) recipe = spec.content;
        }
        std::snprintf(buf, sizeof(buf),
                      "kind=%u name=%s start=%lld end=%lld offset=%lld opacity=%.9g fx=%zu masks=%zu src=%llu "
                      "texto=%s prate=%.9g pmax=%u pemit=%u malha=%llu unidade=%.9g pivo=%.9g,%.9g,%.9g receita=%s",
                      static_cast<unsigned>(l->kind), l->name.c_str(), static_cast<long long>(l->start.value),
                      static_cast<long long>(l->end.value), static_cast<long long>(l->offset.value),
                      static_cast<double>(l->transform.opacity), l->effects.size(), l->masks.size(),
                      static_cast<unsigned long long>(l->source.pack()), l->text.content.c_str(),
                      static_cast<double>(l->particles.rate), l->particles.maxParticles, l->particles.emitterType,
                      static_cast<unsigned long long>(l->model.scene.pack()), static_cast<double>(l->model.unitScale),
                      static_cast<double>(l->model.pivot.x), static_cast<double>(l->model.pivot.y),
                      static_cast<double>(l->model.pivot.z), recipe.c_str());
        out.push_back(buf);
    }
    return out;
}

/// Um spec de texto 3D com TUDO mexido: um campo esquecido na receita (ou mal
/// lido) aparece como diferença de malha, de material ou de pixels no reabrir.
scene3d::Text3DSpec spec_texto3d_cheio() {
    scene3d::Text3DSpec s;
    s.content = "AUREA";
    s.animation = 2;
    s.animationDuration = 3.25f;
    s.animationStagger = 0.21f;
    s.animationAmount = 0.47f;
    s.depth = 0.42f;
    s.alignment = 2;
    s.color = Vec4{0.91f, 0.23f, 0.64f, 1.0f};
    s.metallic = 0.37f;
    s.roughness = 0.61f;
    s.specular = 0.82f;
    s.occlusion = 0.55f;
    s.emissive = Vec3{0.11f, 0.72f, 0.33f};
    s.emissiveStrength = 2.5f;
    s.bevel = true;
    s.bevelWidth = 0.037f;
    s.bevelDepth = 0.021f;
    s.bevelSegments = 5;
    s.bevelRoundness = 0.34f;
    s.regionMaterials = true;
    s.side.color = Vec4{0.13f, 0.17f, 0.19f, 1.0f};
    s.side.metallic = 0.9f;
    s.side.roughness = 0.2f;
    s.bevelMat.color = Vec4{0.95f, 0.95f, 0.97f, 1.0f};
    s.bevelMat.metallic = 1.0f;
    s.bevelMat.roughness = 0.05f;
    return s;
}

void confere_spec3d(const scene3d::Text3DSpec& a, const scene3d::Text3DSpec& b) {
    AUREA_CHECK_EQ(b.content, a.content);
    AUREA_CHECK_EQ(b.animation, a.animation);
    AUREA_CHECK_NEAR(b.animationDuration, a.animationDuration, 1e-4);
    AUREA_CHECK_NEAR(b.animationStagger, a.animationStagger, 1e-4);
    AUREA_CHECK_NEAR(b.animationAmount, a.animationAmount, 1e-4);
    AUREA_CHECK_NEAR(b.depth, a.depth, 1e-4);
    AUREA_CHECK_EQ(b.alignment, a.alignment);
    // As cores vão em hex de 8 bits: o passo é 1/255, então a tolerância é a
    // quantização (e não menor que ela).
    AUREA_CHECK_NEAR(b.color.x, a.color.x, 1e-2);
    AUREA_CHECK_NEAR(b.color.y, a.color.y, 1e-2);
    AUREA_CHECK_NEAR(b.color.z, a.color.z, 1e-2);
    AUREA_CHECK_NEAR(b.metallic, a.metallic, 1e-3);
    AUREA_CHECK_NEAR(b.roughness, a.roughness, 1e-3);
    AUREA_CHECK_NEAR(b.specular, a.specular, 1e-3);
    AUREA_CHECK_NEAR(b.occlusion, a.occlusion, 1e-3);
    AUREA_CHECK_NEAR(b.emissive.x, a.emissive.x, 1e-2);
    AUREA_CHECK_NEAR(b.emissive.y, a.emissive.y, 1e-2);
    AUREA_CHECK_NEAR(b.emissiveStrength, a.emissiveStrength, 1e-2);
    AUREA_CHECK_EQ(b.bevel, a.bevel);
    AUREA_CHECK_NEAR(b.bevelWidth, a.bevelWidth, 1e-4);
    AUREA_CHECK_NEAR(b.bevelDepth, a.bevelDepth, 1e-4);
    AUREA_CHECK_EQ(b.bevelSegments, a.bevelSegments);
    AUREA_CHECK_NEAR(b.bevelRoundness, a.bevelRoundness, 1e-3);
    AUREA_CHECK_EQ(b.regionMaterials, a.regionMaterials);
    AUREA_CHECK_NEAR(b.side.color.x, a.side.color.x, 1e-3);
    AUREA_CHECK_NEAR(b.side.metallic, a.side.metallic, 1e-3);
    AUREA_CHECK_NEAR(b.bevelMat.color.x, a.bevelMat.color.x, 1e-3);
    AUREA_CHECK_NEAR(b.bevelMat.metallic, a.bevelMat.metallic, 1e-3);
    AUREA_CHECK_NEAR(b.bevelMat.roughness, a.bevelMat.roughness, 1e-3);
}

/// Monta o projeto do teste: os CINCO tipos de camada juntos, de propósito —
/// um desalinhamento no streaming de uma contamina as seguintes.
void build_every_kind(Engine& e) {
    VideoImport vi;
    vi.sourcePath = "sintetico";
    vi.displayName = "clipe";
    AUREA_CHECK(e.import_video(vi).ok());

    AUREA_CHECK(e.add_text("Legenda 2D").ok());

    ModelImport mi;
    mi.path = gltf_data("Box.glb");
    if (file_exists(mi.path)) {
        AUREA_CHECK(e.import_model(mi).ok());
    }

    AUREA_CHECK(e.add_particles(0).ok());

    AUREA_CHECK(e.add_text3d(spec_texto3d_cheio()).ok());
}

} // namespace

// Diagnóstico: abre um .aurea QUALQUER (AUREA_DUMP=<caminho>) pelo leitor de
// verdade e imprime o tipo e os dados de cada camada. É o que a UI mostra ao
// reabrir — serve para olhar o arquivo de quem reclamou sem adivinhar.
AUREA_TEST(Persistence, DumpAnyProjectFromEnv) {
    const char* p = std::getenv("AUREA_DUMP");
    if (!p || !*p) { std::printf("(AUREA_DUMP nao definido) "); return; }
    Engine e;
    EngineConfig ec;
    ec.backend = new vk::Backend();
    ec.backendConfig.enableValidation = false;
    ec.disableAutosave = true;
    ec.workerCount = 1;
    AUREA_CHECK(e.initialize(ec).ok());
    const Status s = e.load_project(p);
    std::printf("\n    %s: %s", p, s.ok() ? "abriu" : s.message().data());
    if (!s.ok()) return;
    for (const std::string& row : dump_layers(e)) std::printf("\n    %s", row.c_str());
    std::printf("\n    avisos de carga: notice=%u midias ausentes=%u", e.last_load_notice(), e.last_load_missing_assets());
    // O quadro que a UI mostraria: é aqui que "o texto 3D virou partícula"
    // aparece (ou não) sem depender de nenhum aparelho.
    std::vector<u8> rgba;
    u32 w = 0, h = 0;
    if (e.capture_frame_rgba(480, rgba, w, h).ok() && w && h) {
        Image8 img;
        img.width = w;
        img.height = h;
        img.rgba = std::move(rgba);
        const std::string out = "dump_quadro.png";
        (void)write_png(out.c_str(), img);
        u32 acesos = 0, cor = 0;
        for (u32 y = 0; y < h; ++y) {
            for (u32 x = 0; x < w; ++x) {
                const u8* px = img.at(x, y);
                if (px[0] > 8 || px[1] > 8 || px[2] > 8) ++acesos;
                if (std::abs(static_cast<int>(px[0]) - static_cast<int>(px[1])) > 24
                    || std::abs(static_cast<int>(px[1]) - static_cast<int>(px[2])) > 24) {
                    ++cor;
                }
            }
        }
        std::printf("\n    quadro %ux%u: %u px com algo (%.2f%%), %u com cor forte -> %s", w, h, acesos,
                    100.0 * acesos / static_cast<double>(w * h), cor, out.c_str());
    }
    std::printf("\n");
}

AUREA_TEST(Persistence, EveryLayerKindSurvivesSaveDestroyReopen) {
    AUREA_REQUIRE_GPU();
    const std::string path = std::string(std::getenv("TEMP") ? std::getenv("TEMP") : ".") + "/aurea_teste_tipos.aurea";
    SyntheticConfig cfg;
    cfg.width = 64;
    cfg.height = 36;
    cfg.audioRate = 44100;
    cfg.audioSeconds = 1.0;

    std::vector<std::string> original;
    // Ciclo 0 monta e salva; os seguintes abrem do DISCO, conferem, salvam de
    // novo. Três ciclos pegam também o que só aparece na segunda passagem
    // (ids de asset reciclados, ordem de registro, cache velho).
    for (u32 ciclo = 0; ciclo < 3; ++ciclo) {
        SyntheticFactory factory(cfg);
        std::vector<std::string> rows;
        {
            Engine e;
            EngineConfig ec;
            ec.backend = new vk::Backend();
            ec.backendConfig.enableValidation = false;
            ec.mediaFactory = &factory;
            ec.disableAutosave = true;
            ec.workerCount = 2;
            AUREA_CHECK(e.initialize(ec).ok());
            if (ciclo == 0) {
                AUREA_CHECK(e.new_project(64, 36, 30.0, nullptr).ok());
                build_every_kind(e);
            } else {
                AUREA_CHECK(e.load_project(path.c_str()).ok());
            }
            rows = dump_layers(e);
            AUREA_CHECK_EQ(rows.size(), static_cast<usize>(5));
            if (ciclo == 0) {
                // O Texto 3D tem de existir AQUI como Model3D com receita — se
                // ele já sai errado da criação, o resto do teste não prova nada.
                u32 model = 0, particle = 0, text2d = 0, video = 0, receita = 0;
                const bool tem_caixa = file_exists(gltf_data("Box.glb"));
                for (const std::string& r : rows) {
                    if (r.rfind("kind=10 ", 0) == 0) {
                        ++model;
                        if (r.find("receita=AUREA") != std::string::npos) ++receita;
                    }

                    if (r.rfind("kind=11 ", 0) == 0) ++particle;
                    if (r.rfind("kind=4 ", 0) == 0) { ++text2d; AUREA_CHECK(r.find("texto=Legenda 2D") != std::string::npos); }
                    if (r.rfind("kind=1 ", 0) == 0) ++video;
                }
                AUREA_CHECK_EQ(model, tem_caixa ? 2u : 1u);   // Texto 3D (+ modelo importado)
                AUREA_CHECK_EQ(receita, 1u);
                AUREA_CHECK_EQ(particle, 1u);
                AUREA_CHECK_EQ(text2d, 1u);
                AUREA_CHECK_EQ(video, 1u);
                original = rows;
            } else {
                AUREA_CHECK_EQ(rows.size(), original.size());
                for (usize i = 0; i < rows.size() && i < original.size(); ++i) {
                    // A linha inteira: tipo, nome, tempos, opacidade, contagens,
                    // texto, partícula, asset de malha, escala/pivô e receita.
                    AUREA_CHECK_EQ(rows[i], original[i]);
                }
            }
            AUREA_CHECK(e.save_project(path.c_str()).ok());
        }
        // O motor (e o backend) MORRERAM no fim do escopo: o ciclo seguinte não
        // herda nem cache de asset nem handle de GPU.
        AUREA_CHECK(file_exists(path));
    }
    std::remove(path.c_str());
}

// O ciclo REAL do texto 3D do usuário: monta, salva em disco, MATA o motor
// (backend e caches junto), abre de novo e confere o que voltou. O que se
// compara é a receita CAMPO A CAMPO (não só o conteúdo), o tipo da camada e o
// quadro renderizado — malha ou material reconstruídos diferentes aparecem como
// pixel diferente, e o tipo diferente aparece como kind diferente.
AUREA_TEST(Persistence, Text3DRecipeSurvivesReopenAndRedrawsTheSame) {
    AUREA_REQUIRE_GPU();
    const scene3d::Text3DSpec spec = spec_texto3d_cheio();
    const std::string path = std::string(std::getenv("TEMP") ? std::getenv("TEMP") : ".") + "/aurea_teste_receita.aurea";

    Image8 primeiro;
    for (u32 ciclo = 0; ciclo < 3; ++ciclo) {
        Scene3DRig rig(320, 180);   // motor NOVO a cada volta
        if (ciclo == 0) {
            AUREA_CHECK(rig.e.add_text3d(spec).ok());
        } else {
            AUREA_CHECK(rig.e.load_project(path.c_str()).ok());
        }
        const Composition* c = rig.e.project()->timeline().composition(rig.e.project()->timeline().current());
        const Layer* l = nullptr;
        for (u32 i = 0; i < c->order().size(); ++i) {
            const Layer* cand = c->layer(c->order().at(i));
            if (cand && cand->name == "Texto 3D") l = cand;
        }
        AUREA_CHECK(l != nullptr);
        if (!l) return;
        // O tipo NÃO pode virar outro: partícula (11), modelo (10 continua),
        // nem nada. Era este o sintoma dos usuários.
        AUREA_CHECK(l->kind == LayerKind::Model3D);
        AUREA_CHECK(rig.e.project()->timeline().composition(rig.e.project()->timeline().current())->layers().count() == 1u);
        const Asset* a = rig.e.project()->asset(l->model.scene);
        AUREA_CHECK(a != nullptr);
        if (!a) return;
        AUREA_CHECK(a->kind == AssetKind::Model3D);
        scene3d::Text3DSpec do_arquivo;
        AUREA_CHECK(scene3d::decode_text3d(a->sourcePath, do_arquivo));
        confere_spec3d(spec, do_arquivo);   // receita COMPLETA, campo a campo
        // Enquadramento do import: escala de unidade e pivô na layer.
        AUREA_CHECK(l->model.unitScale > 0.0f);
        const Image8 agora = rig.capture(320);
        if (ciclo == 0) {
            primeiro = agora;
        } else {
            // A imagem é o juiz: mesma malha, mesmo material, mesma cor.
            AUREA_CHECK(max_diff(primeiro, agora) <= 3);
        }
        AUREA_CHECK(rig.e.save_project(path.c_str()).ok());
    }
    std::remove(path.c_str());
}

namespace {

/// O que o sink de passo alinhado coletou (dono: o teste).
struct PaddedResult {
    std::vector<u8> luma;      ///< o quadro lido como o codec lê
    std::vector<i64> pts;
    u32 quadros = 0;
    u32 stride = 1152;
    bool folgaLimpa = true;    ///< a folga do alinhamento ficou intacta
    bool fonteOk = true;       ///< o motor entregou o quadro com passo = largura
    const char* erro = "";
};

/// Sink que se comporta como o MediaCodec: o quadro que chega do motor tem
/// passo = largura, e o "buffer do encoder" tem passo 1152 (alinhamento de 128,
/// o caso de 1080). Escreve pelo MESMO plano que o sink do Android usa e lê de
/// volta como o codec leria — é o caminho inteiro: GPU → plano → arquivo.
class PaddedStrideSink final : public ExportSink {
public:
    explicit PaddedStrideSink(PaddedResult* out) : out_(out) {}
    Status open(const char* path, const VideoStreamConfig& v, const AudioStreamConfig* a) noexcept override {
        w_ = v.width;
        h_ = v.height;
        return proof_.open(path, v, a);
    }
    Status write_video(const u8* y, u32 yStride, const u8* uv, u32 uvStride, i64 ptsUs) noexcept override {
        // O motor entrega passo = largura (as duas texturas têm essa largura).
        if (yStride != w_ || uvStride != w_) {
            out_->fonteOk = false;
            return Status{Errc::InvalidState, "o motor mudou o passo da fonte"};
        }
        media::YuvInputLayout in;
        in.width = w_;
        in.height = h_;
        in.stride = out_->stride;
        in.sliceHeight = h_;
        in.chroma = media::ChromaLayout::SemiPlanar;
        in.capacity = static_cast<std::size_t>(out_->stride) * h_ * 3 / 2;
        const char* why = nullptr;
        media::YuvCopyPlan plan;
        if (!media::plan_yuv_copy(in, plan, &why)) {
            out_->erro = why ? why : "plano invalido";
            return Status{Errc::InvalidState, out_->erro};
        }
        std::vector<u8> buffer(plan.totalBytes, 0xCD);   // encheção: a folga tem de sobrar
        for (u32 r = 0; r < plan.yRows; ++r) {
            std::memcpy(buffer.data() + plan.yOffset + static_cast<usize>(r) * plan.yPitch,
                        y + static_cast<usize>(r) * yStride, plan.yRowBytes);
        }
        for (u32 r = 0; r < plan.cRows; ++r) {
            std::memcpy(buffer.data() + plan.cOffset + static_cast<usize>(r) * plan.cPitch,
                        uv + static_cast<usize>(r) * uvStride, plan.cRowBytes);
        }
        // Como o codec lê: linha r do plano de luma em r·stride, `width` úteis.
        std::vector<u8> lido(static_cast<usize>(w_) * h_);
        for (u32 r = 0; r < h_; ++r) {
            std::memcpy(lido.data() + static_cast<usize>(r) * w_, buffer.data() + static_cast<usize>(r) * out_->stride, w_);
        }
        // A folga do alinhamento tem de continuar intacta: é a prova de que nada
        // foi escrito fora da largura (era onde o deslize aparecia).
        for (u32 r = 0; r < h_ && out_->folgaLimpa; ++r) {
            const u8* folga = buffer.data() + static_cast<usize>(r) * out_->stride + w_;
            for (u32 x = 0; x < out_->stride - w_; ++x) {
                if (folga[x] != 0xCD) { out_->folgaLimpa = false; break; }
            }
        }
        out_->luma = std::move(lido);
        out_->pts.push_back(ptsUs);
        ++out_->quadros;
        proof_.picture(y, yStride, uv, uvStride, ptsUs);
        return OkStatus;
    }
    Status write_audio(const i16* pcm, u32 frames, i64 pts) noexcept override { proof_.pcm(pcm, frames, pts); return OkStatus; }
    Status finish() noexcept override { return proof_.finish(); }
    Status validate_output(const ExportOutputValidation& expected) noexcept override { return proof_.validate(expected); }
    void abort() noexcept override {}

private:
    PaddedResult* out_;
    u32 w_ = 0, h_ = 0;
    CapturedExportProof proof_;
};

std::unique_ptr<ExportSink> make_padded_sink(void* user) {
    return std::unique_ptr<ExportSink>(new PaddedStrideSink(static_cast<PaddedResult*>(user)));
}

} // namespace

AUREA_TEST(Gpu, ExportAt1080WithPaddedStrideHasNoRowShift) {
    AUREA_REQUIRE_GPU();
    // Retrato 1080x1920 com passo 1152 (o caso do print), paisagem 1920x1080 com
    // passo 2048 e um 1080x1080 com 1152. Nos três o buffer do "encoder" é
    // maior que a imagem, que é onde o deslize de linha aparecia.
    const struct { u32 w, h, stride; } casos[] = {{1080, 1920, 1152}, {1920, 1080, 2048}, {1080, 1080, 1152}};
    for (const auto& caso : casos) {
        const u32 w = caso.w, h = caso.h;
        SyntheticConfig cfg;
        cfg.width = w;
        cfg.height = h;
        cfg.pattern = SyntheticPattern::Quadrants;   // borda vertical no meio
        PaddedResult sink;
        sink.stride = caso.stride;
        Engine e;
        EngineConfig ec;
        ec.backend = new vk::Backend();
        ec.backendConfig.enableValidation = false;
        ec.mediaFactory = new SyntheticFactory(cfg);
        ec.exportSinkFactory = &make_padded_sink;
        ec.exportSinkContext = &sink;
        ec.disableAutosave = true;
        ec.workerCount = 2;
        AUREA_CHECK(e.initialize(ec).ok());
        AUREA_CHECK(e.new_project(w, h, 30.0, nullptr).ok());
        VideoImport vi;
        vi.sourcePath = "sintetico";
        vi.displayName = "quadrantes";
        AUREA_CHECK(e.import_video(vi).ok());
        set_duration(e, 3);

        ExportSettings s;
        s.height = std::min(w, h);   // lado menor = 1080
        s.fps = 0.0;
        s.dither = false;
        const Status st = e.start_export(s, "nao-usado.mp4");
        if (!st.ok()) std::printf("    start_export falhou: %s\n", st.message().data());
        AUREA_CHECK(st.ok());
        AUREA_CHECK(wait_export(e, 120000));
        const Engine::ExportProgress p = e.export_progress();
        AUREA_CHECK_EQ(p.result, Errc::Ok);
        AUREA_CHECK_EQ(sink.quadros, 3u);
        AUREA_CHECK_EQ(std::strlen(sink.erro), static_cast<usize>(0));
        AUREA_CHECK(sink.fonteOk);
        // Timestamps exatos a 30 fps e a folga do alinhamento intacta.
        for (usize i = 0; i < sink.pts.size(); ++i) {
            AUREA_CHECK_EQ(sink.pts[i], static_cast<i64>(std::llround(static_cast<f64>(i) * 1e6 / 30.0)));
        }
        AUREA_CHECK(sink.folgaLimpa);
        // O quadro lido como o codec lê: a borda vertical dos quadrantes tem de
        // estar na MESMA coluna em TODAS as linhas. Se cada linha deslizasse
        // 72 bytes (o passo errado), a borda viraria uma diagonal e a coluna
        // mudaria ~16 px a cada linha.
        const std::vector<u8>& L = sink.luma;
        AUREA_CHECK_EQ(L.size(), static_cast<usize>(w) * h);
        u32 colunaMin = w, colunaMax = 0;
        for (u32 r = 0; r < h; r += 7) {   // amostra as linhas: 1080/1920 linhas
            const u8* row = L.data() + static_cast<usize>(r) * w;
            u32 borda = w;
            for (u32 x = 1; x < w; ++x) {
                const int d = std::abs(static_cast<int>(row[x]) - static_cast<int>(row[x - 1]));
                if (d > 60) { borda = x; break; }
            }
            colunaMin = std::min(colunaMin, borda);
            colunaMax = std::max(colunaMax, borda);
        }
        // A borda anda no máximo 2 px (amostragem/compressão de croma), não 72.
        AUREA_CHECK(colunaMax - colunaMin <= 2);
        AUREA_CHECK_MSG(colunaMin >= w / 2 - 4 && colunaMin <= w / 2 + 4, "borda vertical fora do meio");
        std::printf("    %ux%u passo %u: borda vertical entre %u e %u (meio = %u)\n", w, h, caso.stride, colunaMin,
                    colunaMax, w / 2);
        e.shutdown();
    }
}

AUREA_TEST(Gpu, ExportAtDoubleFpsRepeatsEachCompositionFrame) {
    Gpu& g = gpu();
    if (!g.ok) return;
    SyntheticConfig cfg;
    cfg.width = 64;
    cfg.height = 36;
    cfg.pattern = SyntheticPattern::FrameGray;
    ExportRig rig(cfg, 0);
    set_duration(rig.e, 4);

    ExportSettings s;
    s.height = 36;
    s.fps = 60.0;
    s.dither = false;
    AUREA_CHECK(rig.e.start_export(s, "nao-usado.mp4").ok());
    AUREA_CHECK(wait_export(rig.e));
    AUREA_CHECK_EQ(rig.e.export_progress().result, Errc::Ok);
    const CapturedExport& cap = rig.cap;
    AUREA_CHECK_EQ(cap.y.size(), static_cast<usize>(8));   // 4 quadros a 30 = 8 a 60
    if (cap.y.size() < 8) return;
    // O mesmo instante da composição em pares (0,1)(2,3)…, e o nível muda.
    const usize mid = 18 * 64 + 32;
    for (usize k = 0; k < 4; ++k) {
        AUREA_CHECK_EQ(static_cast<int>(cap.y[2 * k][mid]), static_cast<int>(cap.y[2 * k + 1][mid]));
        if (k > 0) AUREA_CHECK(cap.y[2 * k][mid] != cap.y[2 * k - 2][mid]);
    }
    AUREA_CHECK_EQ(cap.pts[1], static_cast<i64>(16667));
}

AUREA_TEST(Gpu, ExportCancelAbortsTheSinkAndFreesThePreview) {
    Gpu& g = gpu();
    if (!g.ok) return;
    SyntheticConfig cfg;
    cfg.width = 64;
    cfg.height = 36;
    ExportRig rig(cfg, 30);   // 30 ms por quadro: dá tempo de cancelar no meio
    set_duration(rig.e, 120);

    ExportSettings s;
    s.height = 36;
    AUREA_CHECK(rig.e.start_export(s, "nao-usado.mp4").ok());
    // Um segundo export ao mesmo tempo é recusado.
    AUREA_CHECK_EQ(rig.e.start_export(s, "outro.mp4").code(), Errc::InvalidState);
    std::this_thread::sleep_for(std::chrono::milliseconds(120));
    AUREA_CHECK(rig.e.cancel_export().ok());
    AUREA_CHECK(wait_export(rig.e));
    const Engine::ExportProgress p = rig.e.export_progress();
    AUREA_CHECK_EQ(p.result, Errc::Cancelled);
    AUREA_CHECK(p.framesDone < 120u);
    AUREA_CHECK(rig.cap.aborted && !rig.cap.finished);
    // A GPU volta a atender o preview (capture usa o mesmo caminho).
    std::vector<u8> rgba;
    u32 w = 0, h = 0;
    AUREA_CHECK(rig.e.capture_frame_rgba(32, rgba, w, h).ok());
}

AUREA_TEST(Gpu, ExportAt60OverA30FpsVideoNeverWaitsForAnInBetweenFrame) {
    // Regressão: composição a 60 sobre vídeo a 30. O instante de cada quadro
    // ímpar ficava a meia distância de dois quadros da fonte; nenhum contava
    // como "exato" e o export esperava 4 s por quadro.
    Gpu& g = gpu();
    if (!g.ok) return;
    SyntheticConfig cfg;
    cfg.width = 64;
    cfg.height = 36;
    cfg.fps = 30.0;
    cfg.pattern = SyntheticPattern::FrameGray;
    SyntheticFactory factory(cfg);
    CapturedExport cap;
    SinkCtx sc{&cap, 0};
    Engine e;
    EngineConfig ec;
    ec.backend = new vk::Backend();
    ec.backendConfig.enableValidation = false;
    ec.mediaFactory = &factory;
    ec.exportSinkFactory = &make_capture_sink;
    ec.exportSinkContext = &sc;
    ec.disableAutosave = true;
    ec.workerCount = 2;
    AUREA_CHECK(e.initialize(ec).ok());
    AUREA_CHECK(e.new_project(64, 36, 60.0, nullptr).ok());
    VideoImport vi;
    vi.sourcePath = "sintetico";
    vi.displayName = "cinza";
    AUREA_CHECK(e.import_video(vi).ok());   // o 1º vídeo traz a composição para 30
    Command fps;
    fps.type = CommandType::CompositionSetFps;
    fps.comp_fps.comp = e.project()->timeline().current();
    fps.comp_fps.fps = 60.0;
    AUREA_CHECK(e.apply_command(fps).ok());
    set_duration(e, 60);   // 1 s a 60

    ExportSettings s;
    s.height = 36;
    s.dither = false;
    const auto t0 = std::chrono::steady_clock::now();
    AUREA_CHECK(e.start_export(s, "nao-usado.mp4").ok());
    AUREA_CHECK(wait_export(e));
    const double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    AUREA_CHECK_EQ(e.export_progress().result, Errc::Ok);
    AUREA_CHECK_EQ(cap.y.size(), static_cast<usize>(60));
    AUREA_CHECK(secs < 3.0);   // antes: ~2 min
    // Cada quadro da fonte aparece em dois quadros de saída seguidos.
    const usize mid = 18 * 64 + 32;
    if (cap.y.size() == 60) {
        for (usize k = 0; k < 30; ++k) AUREA_CHECK_EQ(static_cast<int>(cap.y[2 * k][mid]), static_cast<int>(cap.y[2 * k + 1][mid]));
    }
    e.shutdown();
}

#if defined(AUREA_TEST_VULKAN)
namespace {
std::string gltf_data3(const char* rel) { return std::string(AUREA_TEST_DATA_DIR) + "/gltf/" + rel; }
bool file_exists3(const std::string& p) {
    std::FILE* f = std::fopen(p.c_str(), "rb");
    if (f) std::fclose(f);
    return f != nullptr;
}
} // namespace

AUREA_TEST(Gpu, Scene3DIsInTheExportedFrames) {
    // O 3D do export sai do MESMO renderer do preview: o quadro exportado tem
    // o modelo no centro (luma bem acima do preto de faixa limitada, 16).
    AUREA_REQUIRE_GPU();
    const std::string path = gltf_data3("Box.glb");
    if (!file_exists3(path)) return;
    CapturedExport cap;
    SinkCtx sc{&cap, 0};
    Engine e;
    EngineConfig ec;
    ec.backend = new vk::Backend();
    ec.backendConfig.enableValidation = false;
    ec.exportSinkFactory = &make_capture_sink;
    ec.exportSinkContext = &sc;
    ec.disableAutosave = true;
    ec.workerCount = 2;
    AUREA_CHECK(e.initialize(ec).ok());
    AUREA_CHECK(e.new_project(128, 72, 30.0, nullptr).ok());
    ModelImport mi;
    mi.path = path;
    AUREA_CHECK(e.import_model(mi).ok());
    set_duration(e, 3);
    ExportSettings s;
    s.height = 72;
    s.dither = false;
    AUREA_CHECK(e.start_export(s, "nao-usado.mp4").ok());
    AUREA_CHECK(wait_export(e));
    AUREA_CHECK_EQ(e.export_progress().result, Errc::Ok);
    AUREA_CHECK_EQ(cap.y.size(), static_cast<usize>(3));
    if (cap.y.size() == 3) {
        const int center = cap.y[1][36 * 128 + 64];
        const int corner = cap.y[1][2 * 128 + 2];
        AUREA_CHECK(center > 40);
        AUREA_CHECK(corner <= 17);
    }
    e.shutdown();
}
#endif

namespace {
/// Média dos canais RGB numa faixa horizontal (esquerda/direita da composição).
Vec3 faixa_media(const Image8& img, u32 x0, u32 x1) {
    f64 r = 0, g = 0, b = 0;
    u32 n = 0;
    for (u32 y = 0; y < img.height; ++y) {
        for (u32 x = x0; x < std::min(x1, img.width); ++x) {
            const u8* p = img.at(x, y);
            r += p[0]; g += p[1]; b += p[2];
            ++n;
        }
    }
    const f64 d = static_cast<f64>(std::max(1u, n));
    return Vec3{static_cast<f32>(r / d), static_cast<f32>(g / d), static_cast<f32>(b / d)};
}
f32 dist3(Vec3 a, Vec3 b) { return std::fabs(a.x - b.x) + std::fabs(a.y - b.y) + std::fabs(a.z - b.z); }
} // namespace

AUREA_TEST(Gpu, Text3DPbrReflectsTheEnvironmentAndKeepsItsOwn) {
    AUREA_REQUIRE_GPU();
    if (!text::default_font()) return;
    Scene3DRig rig(320, 180);
    Composition* comp = rig.e.project()->timeline().composition(rig.e.project()->timeline().current());
    const f32 w = static_cast<f32>(comp->width()), h = static_cast<f32>(comp->height());

    scene3d::Text3DSpec spec;
    spec.content = "AUREA";
    spec.color = Vec4{0.8f, 0.82f, 0.85f, 1.0f};
    spec.bevel = true;
    spec.bevelWidth = 0.02f;
    spec.bevelDepth = 0.03f;
    spec.bevelSegments = 3;
    const Result<u64> a = rig.e.add_text3d(spec);
    AUREA_CHECK(a.ok());
    if (!a.ok()) return;
    comp->layer(LayerId::unpack(*a))->transform.position = Vec3{w * 0.30f, h * 0.5f, 0.0f};

    // --- o PBR responde ao material (mesmo caminho dos modelos) ------------
    const Image8 padrao = rig.capture(320);
    scene3d::Text3DSpec espelho = spec;
    espelho.metallic = 1.0f;
    espelho.roughness = 0.03f;
    AUREA_CHECK(rig.e.set_text3d(*a, espelho).ok());
    const Image8 cromado = rig.capture(320);
    scene3d::Text3DSpec mate = spec;
    mate.metallic = 0.0f;
    mate.roughness = 0.95f;
    AUREA_CHECK(rig.e.set_text3d(*a, mate).ok());
    const Image8 fosco = rig.capture(320);
    std::printf("\n    material: padrao->cromado dif %u, cromado->mate dif %u\n", max_diff(padrao, cromado),
                max_diff(cromado, fosco));
    AUREA_CHECK(max_diff(padrao, cromado) > 20);
    AUREA_CHECK(max_diff(cromado, fosco) > 20);

    // --- o HDRI do projeto chega no texto (metal = espelho) ----------------
    AUREA_CHECK(rig.e.set_text3d(*a, espelho).ok());
    const Image8 estudio = rig.capture(320);
    const std::string hdrVerde = write_test_hdr(Vec3{0.05f, 3.0f, 0.1f}, Vec3{0.02f, 0.6f, 0.03f}, "_verde");
    const Result<u64> verde = rig.e.import_hdri(hdrVerde.c_str());
    AUREA_CHECK(verde.ok());
    if (!verde.ok()) return;
    const Image8 comHdri = rig.capture(320);
    std::printf("    hdri do projeto: dif %u\n", max_diff(estudio, comHdri));
    AUREA_CHECK(max_diff(estudio, comHdri) > 20);
    const Vec3 media = faixa_media(comHdri, 0, 320);
    std::printf("    media com hdri verde: r %.1f g %.1f b %.1f\n", media.x, media.y, media.z);
    AUREA_CHECK(media.y > media.x * 1.2f);

    // --- ambiente POR OBJETO: A com o dele, B com o do projeto -------------
    scene3d::Text3DSpec specB = espelho;
    const Result<u64> b = rig.e.add_text3d(specB);
    AUREA_CHECK(b.ok());
    if (!b.ok()) return;
    comp->layer(LayerId::unpack(*b))->transform.position = Vec3{w * 0.72f, h * 0.5f, 0.0f};
    const std::string hdrVermelho = write_test_hdr(Vec3{3.0f, 0.15f, 0.1f}, Vec3{0.6f, 0.02f, 0.02f}, "_vermelho");
    const Result<u64> vermelho = rig.e.import_hdri(hdrVermelho.c_str());
    AUREA_CHECK(vermelho.ok());
    if (!vermelho.ok()) return;
    // A importação acima pôs o vermelho no PROJETO (A e B vermelhos). Dá o
    // verde SÓ para A e mede os dois lados.
    AUREA_CHECK(rig.e.set_object_environment(*a, 1, *verde, 1.0f, 0.0f, 1.0f));
    const Image8 separado = rig.capture(320);
    const Vec3 la = faixa_media(separado, 0, 160);
    const Vec3 rb = faixa_media(separado, 160, 320);
    // A volta ao ambiente do projeto: A fica vermelho como B, e B não se mexe.
    AUREA_CHECK(rig.e.set_object_environment(*a, 0, 0, 1.0f, 0.0f, 1.0f));
    const Image8 igual = rig.capture(320);
    const Vec3 la2 = faixa_media(igual, 0, 160);
    const Vec3 rb2 = faixa_media(igual, 160, 320);
    std::printf("    A proprio->do projeto: A mudou %.1f, B mudou %.1f\n", dist3(la, la2), dist3(rb, rb2));
    std::printf("    A (verde) r %.1f g %.1f | B (vermelho) r %.1f g %.1f\n", la.x, la.y, rb.x, rb.y);
    AUREA_CHECK(dist3(la, la2) > 1.5f);      // A sentiu a troca
    AUREA_CHECK(dist3(rb, rb2) < 0.6f);      // B não — o estado é de cada objeto
    AUREA_CHECK(la.y > la.x * 1.2f);         // A estava com o HDRI verde
    AUREA_CHECK(rb.x > rb.y * 1.2f);         // B com o vermelho do projeto

    // Sombras: o objeto tem o controle dele.
    AUREA_CHECK(rig.e.set_model_shadows(*a, true, true));
    f32 sh[2]{};
    AUREA_CHECK(rig.e.query_model_shadows(*a, sh) && sh[0] == 1.0f && sh[1] == 1.0f);
    AUREA_CHECK(rig.e.set_model_shadows(*a, false, false));
    AUREA_CHECK(rig.e.query_model_shadows(*a, sh) && sh[0] == 0.0f && sh[1] == 0.0f);

    std::remove(hdrVerde.c_str());
    std::remove(hdrVermelho.c_str());
}

AUREA_TEST(Gpu, Text3DRendersEditsUndoesAndSurvivesReopen) {
    AUREA_REQUIRE_GPU();
    Scene3DRig rig(320, 180);
    scene3d::Text3DSpec spec;
    spec.content = "AUREA";
    spec.color = Vec4{1.0f, 0.45f, 0.0f, 1.0f};
    auto id = rig.e.add_text3d(spec);
    AUREA_CHECK(id.ok());
    if (!id.ok()) return;
    auto orange = [](const Image8& img) {
        u32 n = 0;
        for (usize i = 0; i < img.rgba.size(); i += 4)
            if (img.rgba[i] > 90 && img.rgba[i] > img.rgba[i + 1] + 30 && img.rgba[i + 1] > img.rgba[i + 2] + 10) ++n;
        return n;
    };
    const Image8 a = rig.capture(320);
    const u32 na = orange(a);
    // Girada em Y a 60°: as laterais aparecem (a malha tem profundidade).
    Composition* comp = rig.e.project()->timeline().composition(rig.e.project()->timeline().current());
    Layer* l = comp->layer(LayerId::unpack(*id));
    l->transform.rotation = Vec3{0, 60, 0};
    const Image8 t60 = rig.capture(320);
    const u32 turned = orange(t60);
    l->transform.rotation = Vec3{0, 0, 0};
    // Editar: texto maior ocupa mais pixels; desfazer volta ao original.
    scene3d::Text3DSpec longer = spec;
    longer.content = "AUREA\nAUREA";
    AUREA_CHECK(rig.e.set_text3d(*id, longer).ok());
    const u32 nb = orange(rig.capture(320));
    scene3d::Text3DSpec q;
    AUREA_CHECK(rig.e.query_text3d(*id, q) && q.content == longer.content);
    Command u;
    u.type = CommandType::Undo;
    AUREA_CHECK(rig.e.apply_command(u).ok());
    const u32 undone = max_diff(a, rig.capture(320));
    u.type = CommandType::Redo;
    AUREA_CHECK(rig.e.apply_command(u).ok());
    // Salvar e reabrir: a malha é gerada de novo da receita.
    const Image8 before = rig.capture(320);
    const std::string path = std::string(std::getenv("TEMP") ? std::getenv("TEMP") : ".") + "/aurea_teste_texto3d.aurea";
    AUREA_CHECK(rig.e.save_project(path.c_str()).ok());
    AUREA_CHECK(rig.e.load_project(path.c_str()).ok());
    const u32 reopened = max_diff(before, rig.capture(320));
    std::printf("    texto 3D: %u px laranja, girado 60 graus %u, 2 linhas %u, desfazer dif %u, reaberto dif %u\n", na, turned, nb,
                undone, reopened);
    AUREA_CHECK(na > 700);
    AUREA_CHECK(turned > 300 && max_diff(a, t60) > 100);
    AUREA_CHECK(nb > na);
    AUREA_CHECK(undone <= 3);
    AUREA_CHECK(reopened <= 3);
    std::remove(path.c_str());
}

AUREA_TEST(Gpu, UngroupPrecompKeepsTheScreenAndRefusesWhatWouldChange) {
    AUREA_REQUIRE_GPU();
    Scene3DRig rig(320, 180);
    auto a = rig.e.add_shape(0);
    auto b = rig.e.add_shape(9);
    AUREA_CHECK(a.ok() && b.ok());
    auto cur = [&] { return rig.e.project()->timeline().composition(rig.e.project()->timeline().current()); };
    cur()->layer(LayerId::unpack(*a))->transform.position = Vec3{100, 90, 0};
    cur()->layer(LayerId::unpack(*b))->transform.position = Vec3{220, 90, 0};
    const Image8 orig = rig.capture(320);
    u64 ids[2] = {*a, *b};
    // 1. Grupo sem transform: volta direto, sem Nulo.
    auto pre = rig.e.precompose(ids, 2);
    AUREA_CHECK(pre.ok());
    auto n1 = rig.e.ungroup_precomp(*pre);
    AUREA_CHECK(n1.ok() && *n1 == 2u);
    const u32 layers1 = cur()->layers().count();
    const u32 d1 = max_diff(orig, rig.capture(320));
    // 2. Grupo movido, girado, com escala animada e entrada aparada: um Nulo
    //    leva o transform; a tela fica igual em dois instantes.
    std::vector<u64> now;
    for (u32 i = 0; i < cur()->order().size(); ++i) now.push_back(cur()->order().at(i).pack());
    pre = rig.e.precompose(now.data(), static_cast<u32>(now.size()));
    AUREA_CHECK(pre.ok());
    Layer* p = cur()->layer(LayerId::unpack(*pre));
    p->transform.position = Vec3{180, 100, 0};
    p->transform.rotation = Vec3{0, 0, 20};
    Track& sx = p->tracks.get_or_create(TrackProperty::ScaleX);
    sx.keys = {Keyframe{FrameIndex{0}, 0.6f}, Keyframe{FrameIndex{30}, 1.2f}};
    p->start = FrameIndex{p->start.value + 5};
    p->offset = FrameIndex{p->offset.value + 5};
    seek_frame(rig.e, 8);
    const Image8 g8 = rig.capture(320);
    seek_frame(rig.e, 20);
    const Image8 g20 = rig.capture(320);
    auto n2 = rig.e.ungroup_precomp(*pre);
    AUREA_CHECK(n2.ok() && *n2 == 2u);
    const u32 layers2 = cur()->layers().count();
    seek_frame(rig.e, 8);
    // Com transform o grupo é amostrado de uma textura intermediária; solto,
    // cada forma é vetorial: só a borda antisserrilhada muda. Mede-se a média
    // e a fração de pixels que mudam MUITO (forma fora do lugar).
    auto edge = [](const Image8& x, const Image8& y, f64* mean) {
        u64 sum = 0, big = 0, n = 0;
        for (usize i = 0; i + 3 < x.rgba.size() && i + 3 < y.rgba.size(); i += 4, ++n) {
            const u32 d = static_cast<u32>(std::abs(x.rgba[i] - y.rgba[i]));
            sum += d;
            big += d > 128;
        }
        *mean = static_cast<f64>(sum) / std::max<u64>(1, n);
        return static_cast<f64>(big) / std::max<u64>(1, n);
    };
    f64 m8 = 0, m20 = 0;
    const f64 b8 = edge(g8, rig.capture(320), &m8);
    seek_frame(rig.e, 20);
    const f64 b20 = edge(g20, rig.capture(320), &m20);
    // Desfazer devolve a camada do grupo.
    Command u;
    u.type = CommandType::Undo;
    AUREA_CHECK(rig.e.apply_command(u).ok());
    const bool back = cur()->layer(LayerId::unpack(*pre)) != nullptr;
    // 3. Opacidade no grupo mudaria a mistura das sobreposições: recusa.
    cur()->layer(LayerId::unpack(*pre))->transform.opacity = 0.5f;
    std::string why;
    auto n3 = rig.e.ungroup_precomp(*pre, &why);
    std::printf("    desagrupar: direto dif %u (%u camadas); com Nulo media %.3f/%.3f, pixels muito diferentes %.4f%%/%.4f%% (%u camadas); desfazer %s; opacidade recusada: \"%s\"\n", d1,
                layers1, m8, m20, b8 * 100, b20 * 100, layers2, back ? "ok" : "falhou", why.c_str());
    AUREA_CHECK(layers1 == 2u && d1 <= 2);
    AUREA_CHECK(layers2 == 3u && m8 < 0.5 && m20 < 0.5 && b8 < 0.002 && b20 < 0.002);
    AUREA_CHECK(back);
    AUREA_CHECK(!n3.ok() && !why.empty());
}

AUREA_TEST(Gpu, MotionBlurWorksOn3DLayersAndModels) {
    AUREA_REQUIRE_GPU();
    auto run = [&](bool model, u32& sharpW, u32& blurW, u32& stillDiff) {
        Scene3DRig rig(400, 200);
        Result<u64> id = Status{Errc::NotFound};
        if (model) {
            const std::string path = gltf_data("Box.glb");
            if (!file_exists(path)) return false;
            ModelImport mi;
            mi.path = path;
            id = rig.e.import_model(mi);
        } else {
            id = rig.e.add_shape(10);
        }
        AUREA_CHECK(id.ok());
        if (!id.ok()) return false;
        Composition* comp = rig.e.project()->timeline().composition(rig.e.project()->timeline().current());
        Layer* l = comp->layer(LayerId::unpack(*id));
        if (model) l->model.unitScale *= 0.35f;              // caixa pequena: o rastro cabe no quadro
        else l->transform.rotation = Vec3{0, 30, 0};         // forma inclinada: vive no espaço 3D
        Track& px = l->tracks.get_or_create(TrackProperty::PositionX);
        px.set(l->local_time(FrameIndex{0}), 100.0f);
        px.set(l->local_time(FrameIndex{10}), 300.0f);
        seek_frame(rig.e, 5);
        sharpW = lit_box(rig.capture(400)).w();
        AUREA_CHECK(rig.e.set_motion_blur(*id, true));
        blurW = lit_box(rig.capture(400)).w();
        AUREA_CHECK(rig.e.set_layer_motion_blur_length(*id, 0.0f));
        const u32 zeroW = lit_box(rig.capture(400)).w();
        AUREA_CHECK(rig.e.set_layer_motion_blur_length(*id, 4.0f));
        const u32 longW = lit_box(rig.capture(400)).w();
        std::printf("    %s trail widths: sharp=%u 0x=%u 1x=%u 4x=%u\n",
                    model ? "model" : "plane", sharpW, zeroW, blurW, longW);
        AUREA_CHECK(zeroW <= sharpW + 1);
        AUREA_CHECK(longW >= blurW + 20);
        AUREA_CHECK(rig.e.set_layer_motion_blur_length(*id, 1.0f));
        px.clear();                                           // parado: o desfoque não muda nada
        const Image8 still = rig.capture(400);
        AUREA_CHECK(rig.e.set_motion_blur(*id, false));
        stillDiff = max_diff(still, rig.capture(400));
        return true;
    };
    u32 s2 = 0, b2 = 0, d2 = 0, s3 = 0, b3 = 0, d3 = 0;
    const bool shape = run(false, s2, b2, d2);
    const bool box = run(true, s3, b3, d3);
    std::printf("    forma em 3D: largura %u -> %u (parada dif %u); modelo 3D: largura %u -> %u (parado dif %u)\n", s2, b2, d2, s3, b3, d3);
    // 180° a 20 px/quadro = rastro de ~10 px.
    if (shape) {
        AUREA_CHECK(b2 >= s2 + 6 && b2 <= s2 + 14);
        AUREA_CHECK(d2 <= 1);
    }
    if (box) {
        AUREA_CHECK(b3 >= s3 + 6 && b3 <= s3 + 14);
        AUREA_CHECK(d3 <= 1);
    }
}

AUREA_TEST(Gpu, FrameBlendMixesNeighbourSourceFramesInSlowMotion) {
    AUREA_REQUIRE_GPU();
    SyntheticConfig cfg;
    cfg.width = 96;
    cfg.height = 54;
    cfg.frameCount = 300;
    cfg.pattern = SyntheticPattern::FrameGray;
    SyntheticFactory factory(cfg);
    Engine e;
    EngineConfig ec;
    ec.backend = new vk::Backend();
    ec.backendConfig.framesInFlight = 2;
    ec.mediaFactory = &factory;
    ec.workerCount = 2;
    ec.disableAutosave = true;
    AUREA_CHECK(e.initialize(ec).ok());
    AUREA_CHECK(e.new_project(96, 54, 30.0, "mistura").ok());
    VideoImport imp;
    imp.sourcePath = "sintetico";
    imp.displayName = "clipe";
    auto layer = e.import_video(imp);
    AUREA_CHECK(layer.ok());
    if (!layer.ok()) { e.shutdown(); return; }
    {
        Composition* c = e.project()->timeline().composition(e.project()->timeline().current());
        Layer* l = c->layer(LayerId::unpack(*layer));
        l->speed = 0.5f;                                   // câmera lenta: 2 quadros da tela por quadro da fonte
        l->end = FrameIndex{l->start.value + 400};
        c->set_duration(FrameIndex{400});
    }
    TextureDesc d;
    d.width = 96;
    d.height = 54;
    d.format = SurfaceFormat::RGBA16F;
    d.renderTarget = true;
    d.transferSrc = true;
    const TextureHandle target = *e.gpu()->create_texture(d);
    std::vector<u16> half(96 * 54 * 4);
    auto shown = [&](i64 frame) {
        Command seek;
        seek.type = CommandType::PlaybackSeek;
        seek.seek.time = tick_at(FrameIndex{frame}, 30.0);
        AUREA_CHECK(e.submit_commands(&seek, 1) == 1);
        AUREA_CHECK(e.render_offscreen(target, 96, 54).ok());
        AUREA_CHECK(e.gpu()->read_texture(target, half.data(), 96 * 8).ok());
        return srgb_encode(half_to_float(half[(27 * 96 + 48) * 4])) * 219.0f + 16.0f;
    };
    const f32 off = shown(101);                             // fonte 50,5 sem mistura = quadro 50
    AUREA_CHECK(e.set_frame_blend(*layer, 1));
    const f32 mixed = shown(101);
    const f32 onGrid = shown(100);                          // fonte 50,0: exato, nada a misturar
    auto lin = [](u32 f) { return srgb_decode((static_cast<f32>(frame_gray_code(f)) - 16.0f) / 219.0f); };
    const f32 expected = srgb_encode((lin(50) + lin(51)) * 0.5f) * 219.0f + 16.0f;
    std::printf("    mistura de quadros: sem %.2f (quadro 50 = %u), com %.2f (esperado %.2f; 51 = %u), na grade %.2f\n", off,
                frame_gray_code(50), mixed, expected, frame_gray_code(51), onGrid);
    AUREA_CHECK_NEAR(off, frame_gray_code(50), 0.5);
    AUREA_CHECK_NEAR(mixed, expected, 0.8);
    AUREA_CHECK_NEAR(onGrid, frame_gray_code(50), 0.5);
    e.gpu()->destroy_texture(target);
    e.shutdown();
}

AUREA_TEST(Gpu, OpticalFlowPlacesTheMovingSquareBetweenFrames) {
    AUREA_REQUIRE_GPU();
    SyntheticConfig cfg;
    cfg.width = 96;
    cfg.height = 54;
    cfg.frameCount = 300;
    cfg.pattern = SyntheticPattern::FastSquare;
    SyntheticFactory factory(cfg);
    Engine e;
    EngineConfig ec;
    ec.backend = new vk::Backend();
    ec.backendConfig.framesInFlight = 2;
    ec.mediaFactory = &factory;
    ec.workerCount = 2;
    ec.disableAutosave = true;
    AUREA_CHECK(e.initialize(ec).ok());
    AUREA_CHECK(e.new_project(96, 54, 30.0, "flow").ok());
    VideoImport imp;
    imp.sourcePath = "sintetico";
    imp.displayName = "clipe";
    auto layer = e.import_video(imp);
    AUREA_CHECK(layer.ok());
    if (!layer.ok()) { e.shutdown(); return; }
    {
        Composition* c = e.project()->timeline().composition(e.project()->timeline().current());
        Layer* l = c->layer(LayerId::unpack(*layer));
        l->speed = 0.5f;
        l->end = FrameIndex{l->start.value + 400};
        c->set_duration(FrameIndex{400});
    }
    TextureDesc d;
    d.width = 96;
    d.height = 54;
    d.format = SurfaceFormat::RGBA16F;
    d.renderTarget = true;
    d.transferSrc = true;
    const TextureHandle target = *e.gpu()->create_texture(d);
    std::vector<u16> half(96 * 54 * 4);
    // Linha do meio: colunas com contraste de xadrez "cheio" (preto ou branco
    // de verdade) e o centro delas. Fantasma de mistura = meio-tom.
    struct Row { u32 full; f32 center; };
    auto row = [&](i64 frame) {
        Command seek;
        seek.type = CommandType::PlaybackSeek;
        seek.seek.time = tick_at(FrameIndex{frame}, 30.0);
        AUREA_CHECK(e.submit_commands(&seek, 1) == 1);
        AUREA_CHECK(e.render_offscreen(target, 96, 54).ok());
        AUREA_CHECK(e.gpu()->read_texture(target, half.data(), 96 * 8).ok());
        Row r{0, 0};
        f32 sum = 0, n = 0;
        for (u32 x = 0; x < 96; ++x) {
            const f32 v = srgb_encode(half_to_float(half[(27 * 96 + x) * 4])) * 219.0f + 16.0f;
            if (v > 215.0f || v < 40.0f) { ++r.full; sum += static_cast<f32>(x); n += 1; }
        }
        r.center = n > 0 ? sum / n : -1;
        return r;
    };
    const Row a = row(100);                                  // fonte 50 (quadrado em x = 28)
    const Row b = row(102);                                  // fonte 51 (x = 36)
    AUREA_CHECK(e.set_frame_blend(*layer, 1));
    const Row mix = row(101);                                // fonte 50,5
    AUREA_CHECK(e.set_frame_blend(*layer, 2));
    const Row flow = row(101);
    std::printf("    optical flow: quadros %u px cheios em %.1f / %u em %.1f; mistura %u px cheios; movimento %u px cheios em %.1f (esperado %.1f)\n",
                a.full, a.center, b.full, b.center, mix.full, flow.full, flow.center, (a.center + b.center) * 0.5f);
    AUREA_CHECK(std::fabs(a.center - static_cast<f32>(fast_square_x(50))) < 1.0f);
    AUREA_CHECK(mix.full < a.full / 2);                       // mistura: dois fantasmas em meio-tom
    AUREA_CHECK(flow.full >= a.full * 7 / 10);                // movimento: um quadrado nítido
    AUREA_CHECK(std::fabs(flow.center - (a.center + b.center) * 0.5f) < 1.5f);
    e.gpu()->destroy_texture(target);
    e.shutdown();
}

// Qualidade do "Movimento suave" (0.1.8, retorno de beta: "parece glitchy"):
// uma textura que desliza 5,25 px/quadro em x e 1,75 em y, em câmera lenta
// 0,5×. No meio de dois quadros da fonte, o quadro inventado é comparado com
// a textura EXATA no meio-quadro. A mistura erra muito (dois fantasmas); o
// movimento de pixels tem de chegar perto da verdade.
AUREA_TEST(Gpu, SmoothMotionMidFrameMatchesTheTrueSlidingTexture) {
    AUREA_REQUIRE_GPU();
    constexpr u32 W = 192, H = 108;
    SyntheticConfig cfg;
    cfg.width = W;
    cfg.height = H;
    cfg.frameCount = 300;
    cfg.pattern = SyntheticPattern::PanTexture;
    SyntheticFactory factory(cfg);
    Engine e;
    EngineConfig ec;
    ec.backend = new vk::Backend();
    ec.backendConfig.framesInFlight = 2;
    ec.mediaFactory = &factory;
    ec.workerCount = 2;
    ec.disableAutosave = true;
    AUREA_CHECK(e.initialize(ec).ok());
    AUREA_CHECK(e.new_project(W, H, 30.0, "flow quality").ok());
    VideoImport imp;
    imp.sourcePath = "sintetico";
    imp.displayName = "clipe";
    auto layer = e.import_video(imp);
    AUREA_CHECK(layer.ok());
    if (!layer.ok()) { e.shutdown(); return; }
    {
        Composition* c = e.project()->timeline().composition(e.project()->timeline().current());
        Layer* l = c->layer(LayerId::unpack(*layer));
        l->speed = 0.5f;
        l->end = FrameIndex{l->start.value + 400};
        c->set_duration(FrameIndex{400});
    }
    TextureDesc d;
    d.width = W;
    d.height = H;
    d.format = SurfaceFormat::RGBA16F;
    d.renderTarget = true;
    d.transferSrc = true;
    const TextureHandle target = *e.gpu()->create_texture(d);
    std::vector<u16> half(static_cast<usize>(W) * H * 4);
    // Erro médio (níveis de 8 bits) no miolo, contra a textura no quadro `truth`.
    auto error_at = [&](i64 frame, f64 truth) {
        Command seek;
        seek.type = CommandType::PlaybackSeek;
        seek.seek.time = tick_at(FrameIndex{frame}, 30.0);
        AUREA_CHECK(e.submit_commands(&seek, 1) == 1);
        AUREA_CHECK(e.render_offscreen(target, W, H).ok());
        AUREA_CHECK(e.gpu()->read_texture(target, half.data(), W * 8).ok());
        f64 sum = 0;
        u32 n = 0;
        for (u32 y = 16; y < H - 16; ++y)
            for (u32 x = 16; x < W - 16; ++x) {
                const f64 v = srgb_encode(half_to_float(half[(static_cast<usize>(y) * W + x) * 4])) * 219.0 + 16.0;
                sum += std::fabs(v - pan_texture_value(x, y, truth));
                ++n;
            }
        return sum / std::max(1u, n);
    };
    const f64 exact = error_at(100, 50.0);            // quadro da fonte de verdade
    AUREA_CHECK(e.set_frame_blend(*layer, 1));
    const f64 blend = error_at(101, 50.5);            // fonte 50,5
    AUREA_CHECK(e.set_frame_blend(*layer, 2));
    const f64 flow = error_at(101, 50.5);
    const f64 flow2 = error_at(121, 60.5);
    std::printf("    movimento suave: erro medio exato %.2f, mistura %.2f, movimento %.2f / %.2f (niveis de 8 bits)\n",
                exact, blend, flow, flow2);
    AUREA_CHECK(exact < 2.5);
    AUREA_CHECK(flow < blend * 0.5);
    AUREA_CHECK(flow2 < blend * 0.5);
    AUREA_CHECK(flow < 6.0 && flow2 < 6.0);
    e.gpu()->destroy_texture(target);
    e.shutdown();
}

// O caso difícil: disco texturizado passando rápido por cima de um fundo que
// anda para o outro lado. Mede o erro no anel em volta do disco (onde pixels
// aparecem e somem) e no resto. O padrão repete a cada 16 quadros.
AUREA_TEST(Gpu, SmoothMotionHandlesAnOccludingDisc) {
    AUREA_REQUIRE_GPU();
    constexpr u32 W = 256, H = 144;
    SyntheticConfig cfg;
    cfg.width = W;
    cfg.height = H;
    cfg.frameCount = 300;
    cfg.pattern = SyntheticPattern::PanOcclusion;
    SyntheticFactory factory(cfg);
    Engine e;
    EngineConfig ec;
    ec.backend = new vk::Backend();
    ec.backendConfig.framesInFlight = 2;
    ec.mediaFactory = &factory;
    ec.workerCount = 2;
    ec.disableAutosave = true;
    AUREA_CHECK(e.initialize(ec).ok());
    AUREA_CHECK(e.new_project(W, H, 30.0, "flow occlusion").ok());
    VideoImport imp;
    imp.sourcePath = "sintetico";
    imp.displayName = "clipe";
    auto layer = e.import_video(imp);
    AUREA_CHECK(layer.ok());
    if (!layer.ok()) { e.shutdown(); return; }
    {
        Composition* c = e.project()->timeline().composition(e.project()->timeline().current());
        Layer* l = c->layer(LayerId::unpack(*layer));
        l->speed = 0.5f;
        l->end = FrameIndex{l->start.value + 400};
        c->set_duration(FrameIndex{400});
    }
    TextureDesc d;
    d.width = W;
    d.height = H;
    d.format = SurfaceFormat::RGBA16F;
    d.renderTarget = true;
    d.transferSrc = true;
    const TextureHandle target = *e.gpu()->create_texture(d);
    std::vector<u16> half(static_cast<usize>(W) * H * 4);
    struct Err { f64 ring, rest; };
    auto error_at = [&](i64 frame, f64 truth) {
        Command seek;
        seek.type = CommandType::PlaybackSeek;
        seek.seek.time = tick_at(FrameIndex{frame}, 30.0);
        AUREA_CHECK(e.submit_commands(&seek, 1) == 1);
        AUREA_CHECK(e.render_offscreen(target, W, H).ok());
        AUREA_CHECK(e.gpu()->read_texture(target, half.data(), W * 8).ok());
        f64 cx, cy;
        pan_occlusion_disc(truth, cx, cy);
        if (std::getenv("AUREA_FLOW_DUMP")) {
            // Depuração: render | verdade | erro×4 lado a lado.
            test::Image8 img;
            img.width = W * 3; img.height = H; img.rgba.assign(static_cast<usize>(W) * 3 * H * 4, 255);
            for (u32 y = 0; y < H; ++y) for (u32 x = 0; x < W; ++x) {
                const f64 v = srgb_encode(half_to_float(half[(static_cast<usize>(y) * W + x) * 4])) * 219.0 + 16.0;
                const f64 tv = pan_occlusion_value(x, y, truth);
                const u8 vals[3] = {static_cast<u8>(std::clamp(v, 0.0, 255.0)), static_cast<u8>(std::clamp(tv, 0.0, 255.0)),
                                    static_cast<u8>(std::clamp(std::fabs(v - tv) * 4.0, 0.0, 255.0))};
                for (u32 k = 0; k < 3; ++k) {
                    u8* q = &img.rgba[(static_cast<usize>(y) * W * 3 + k * W + x) * 4];
                    q[0] = q[1] = q[2] = vals[k];
                }
            }
            (void)test::write_png(std::string(std::getenv("AUREA_FLOW_DUMP")) + "_" + std::to_string(frame) + ".png", img);
        }
        f64 ring = 0, rest = 0;
        u32 nr = 0, nn = 0;
        for (u32 y = 8; y < H - 8; ++y)
            for (u32 x = 8; x < W - 8; ++x) {
                const f64 v = srgb_encode(half_to_float(half[(static_cast<usize>(y) * W + x) * 4])) * 219.0 + 16.0;
                const f64 err = std::fabs(v - pan_occlusion_value(x, y, truth));
                const f64 r = std::hypot(x - cx, y - cy);
                if (std::fabs(r - kPanOcclusionRadius) < 8.0) { ring += err; ++nr; }
                else { rest += err; ++nn; }
            }
        return Err{ring / std::max(1u, nr), rest / std::max(1u, nn)};
    };
    // Fonte 3,5, 6,5 e 9,5 (meio de dois quadros; o disco fica no quadro).
    AUREA_CHECK(e.set_frame_blend(*layer, 1));
    const Err blend = error_at(7, 3.5);
    AUREA_CHECK(e.set_frame_blend(*layer, 2));
    Err flow{0, 0};
    for (const i64 f : {7LL, 13LL, 19LL}) {
        const Err one = error_at(f, static_cast<f64>(f) * 0.5);
        flow.ring += one.ring / 3.0;
        flow.rest += one.rest / 3.0;
    }
    std::printf("    oclusao: mistura anel %.2f resto %.2f; movimento anel %.2f resto %.2f (niveis de 8 bits)\n",
                blend.ring, blend.rest, flow.ring, flow.rest);
    AUREA_CHECK(flow.rest < blend.rest * 0.5);
    AUREA_CHECK(flow.ring < blend.ring);
    e.gpu()->destroy_texture(target);
    e.shutdown();
}

AUREA_TEST(Gpu, TimeRemapGraphEditsPointsAndTheVideoFollows) {
    AUREA_REQUIRE_GPU();
    SyntheticConfig cfg;
    cfg.width = 96;
    cfg.height = 54;
    cfg.frameCount = 300;
    cfg.pattern = SyntheticPattern::FrameGray;
    SyntheticFactory factory(cfg);
    Engine e;
    EngineConfig ec;
    ec.backend = new vk::Backend();
    ec.backendConfig.framesInFlight = 2;
    ec.mediaFactory = &factory;
    ec.workerCount = 2;
    ec.disableAutosave = true;
    AUREA_CHECK(e.initialize(ec).ok());
    AUREA_CHECK(e.new_project(96, 54, 30.0, "remap").ok());
    VideoImport imp;
    imp.sourcePath = "sintetico";
    imp.displayName = "clipe";
    auto layer = e.import_video(imp);
    AUREA_CHECK(layer.ok());
    if (!layer.ok()) { e.shutdown(); return; }
    TextureDesc d;
    d.width = 96;
    d.height = 54;
    d.format = SurfaceFormat::RGBA16F;
    d.renderTarget = true;
    d.transferSrc = true;
    const TextureHandle target = *e.gpu()->create_texture(d);
    std::vector<u16> half(96 * 54 * 4);
    auto shown = [&](i64 frame) {
        Command seek;
        seek.type = CommandType::PlaybackSeek;
        seek.seek.time = tick_at(FrameIndex{frame}, 30.0);
        AUREA_CHECK(e.submit_commands(&seek, 1) == 1);
        AUREA_CHECK(e.render_offscreen(target, 96, 54).ok());
        AUREA_CHECK(e.gpu()->read_texture(target, half.data(), 96 * 8).ok());
        return srgb_encode(half_to_float(half[(27 * 96 + 48) * 4])) * 219.0f + 16.0f;
    };
    AUREA_CHECK(e.set_time_remap(*layer, true));
    f32 q[5 + 7 * 16];
    AUREA_CHECK(e.query_time_remap(*layer, q, 5 + 7 * 16) == 5 + 7 * 2);
    const f32 before = shown(150);
    // Inserir no meio: a curva não muda.
    const i32 mid = e.edit_time_remap_key(*layer, -1, 150, 0.0f, -1);
    const u32 floats = e.query_time_remap(*layer, q, 5 + 7 * 16);
    const f32 inserted = shown(150);
    // Mover o ponto do meio para o quadro 40 da fonte: no 150 da tela aparece o 40.
    AUREA_CHECK(e.edit_time_remap_key(*layer, mid, 150, 40.0f, -1) == mid);
    const f32 moved = shown(150);
    const f32 halfway = shown(75);                                  // 0 → 40 em 150 quadros: fonte 20
    // Congelar (Hold) do início até o ponto: tudo mostra o quadro 0.
    AUREA_CHECK(e.edit_time_remap_key(*layer, 0, 0, 0.0f, static_cast<i32>(Interpolation::Hold)) == 0);
    const f32 frozen = shown(100);
    // Apagar o ponto do meio: volta à reta original.
    AUREA_CHECK(e.edit_time_remap_key(*layer, 0, 0, 0.0f, static_cast<i32>(Interpolation::Linear)) == 0);
    AUREA_CHECK(e.remove_time_remap_key(*layer, static_cast<u32>(mid)));
    const f32 removed = shown(150);
    AUREA_CHECK(!e.remove_time_remap_key(*layer, 0));                // ficam pelo menos dois
    std::printf("    curva de tempo: 150 -> %.1f; inserido %.1f; ponto em 40 -> %.1f (75 = %.1f); congelado %.1f; apagado %.1f; floats %u\n",
                before, inserted, moved, halfway, frozen, removed, floats);
    AUREA_CHECK_NEAR(before, frame_gray_code(150), 0.5);
    AUREA_CHECK(mid == 1 && floats == 5 + 7 * 3);
    AUREA_CHECK_NEAR(inserted, frame_gray_code(150), 0.5);
    AUREA_CHECK_NEAR(moved, frame_gray_code(40), 0.5);
    AUREA_CHECK_NEAR(halfway, frame_gray_code(20), 0.5);
    AUREA_CHECK_NEAR(frozen, frame_gray_code(0), 0.5);
    AUREA_CHECK_NEAR(removed, frame_gray_code(150), 0.5);
    // Three-key ping-pong: export/still sampling uses the same source clock.
    const i32 peak = e.edit_time_remap_key(*layer, -1, 150, 0.f, -1);
    AUREA_CHECK_EQ(peak, 1);
    AUREA_CHECK_EQ(e.edit_time_remap_key(*layer, 2, 300, 0.f, -1), 2);
    for (i64 frame : {0LL, 30LL, 75LL, 149LL, 150LL, 180LL, 225LL, 299LL}) {
        const u32 source = static_cast<u32>(frame <= 150 ? frame : 300 - frame);
        AUREA_CHECK_NEAR(shown(frame), frame_gray_code(source), .5);
    }
    AUREA_CHECK(e.reverse_time_remap(*layer));
    for (i64 frame : {0LL, 30LL, 75LL, 149LL, 150LL, 180LL, 225LL, 299LL}) {
        const i64 mirrored = 299 - frame;
        const u32 source = static_cast<u32>(mirrored <= 150 ? mirrored : 300 - mirrored);
        AUREA_CHECK_NEAR(shown(frame), frame_gray_code(source), .5);
    }
    e.gpu()->destroy_texture(target);
    e.shutdown();
}

AUREA_TEST(Gpu, VectorBlurSmearsFootageMotionAndFlowIsCached) {
    AUREA_REQUIRE_GPU();
    SyntheticConfig cfg;
    cfg.width = 96;
    cfg.height = 54;
    cfg.frameCount = 300;
    cfg.pattern = SyntheticPattern::FastSquare;
    SyntheticFactory factory(cfg);
    Engine e;
    EngineConfig ec;
    ec.backend = new vk::Backend();
    ec.backendConfig.framesInFlight = 2;
    ec.mediaFactory = &factory;
    ec.workerCount = 2;
    ec.disableAutosave = true;
    AUREA_CHECK(e.initialize(ec).ok());
    AUREA_CHECK(e.new_project(96, 54, 30.0, "vetor").ok());
    VideoImport imp;
    imp.sourcePath = "sintetico";
    imp.displayName = "clipe";
    auto layer = e.import_video(imp);
    AUREA_CHECK(layer.ok());
    if (!layer.ok()) { e.shutdown(); return; }
    TextureDesc d;
    d.width = 96;
    d.height = 54;
    d.format = SurfaceFormat::RGBA16F;
    d.renderTarget = true;
    d.transferSrc = true;
    const TextureHandle target = *e.gpu()->create_texture(d);
    std::vector<u16> half(96 * 54 * 4);
    // Linha e coluna do meio: meio-tons na horizontal (o quadrado corre em x)
    // e na vertical (não corre em y).
    auto measure = [&](i64 frame, u32& halfX, u32& halfY) {
        Command seek;
        seek.type = CommandType::PlaybackSeek;
        seek.seek.time = tick_at(FrameIndex{frame}, 30.0);
        AUREA_CHECK(e.submit_commands(&seek, 1) == 1);
        AUREA_CHECK(e.render_offscreen(target, 96, 54).ok());
        AUREA_CHECK(e.gpu()->read_texture(target, half.data(), 96 * 8).ok());
        auto code = [&](u32 x, u32 y) { return srgb_encode(half_to_float(half[(y * 96 + x) * 4])) * 219.0f + 16.0f; };
        halfX = halfY = 0;
        const u32 cx = static_cast<u32>(fast_square_x(frame));
        // Borda de fora do quadrado (fundo ~100..130 contra xadrez 20/235): meio-tom = nem fundo nem xadrez.
        for (u32 x = 0; x < 96; ++x) { const f32 v = code(x, 17 + 3); if (v > 45.0f && v < 90.0f) ++halfX; }
        for (u32 y = 0; y < 54; ++y) { const f32 v = code(cx - 8, y); if (v > 45.0f && v < 90.0f) ++halfY; }
    };
    u32 sx = 0, sy = 0, bx = 0, by = 0;
    measure(50, sx, sy);
    AUREA_CHECK(e.set_vector_blur(*layer, 1.0f));
    u32 h0 = 0, m0 = 0;
    e.flow_cache_stats(h0, m0);
    measure(50, bx, by);
    u32 bx2 = 0, by2 = 0;
    measure(50, bx2, by2);                      // o mesmo quadro de novo: fluxo do cache
    u32 h1 = 0, m1 = 0;
    e.flow_cache_stats(h1, m1);
    std::printf("    desfoque vetorial: meio-tons em x %u -> %u (y %u -> %u); repetido x %u; cache do fluxo +%u acertos, +%u calculos\n", sx, bx, sy, by,
                bx2, h1 - h0, m1 - m0);
    AUREA_CHECK(bx >= sx + 4);                  // 8 px/quadro × 180° = rastro de ~4 px em cada borda vertical
    AUREA_CHECK(by <= sy + 2);                  // nada na vertical
    AUREA_CHECK(bx2 == bx);
    AUREA_CHECK(h1 > h0);
    // A frozen remap must remain sharp with vector blur enabled. The stored
    // clip speed is still 1, but the actual source shutter travels nowhere.
    AUREA_CHECK(e.set_time_remap(*layer, true));
    AUREA_CHECK(e.edit_time_remap_key(*layer, 0, 0, 50.0f, static_cast<i32>(Interpolation::Linear)) == 0);
    AUREA_CHECK(e.edit_time_remap_key(*layer, 1, 299, 50.0f, static_cast<i32>(Interpolation::Linear)) == 1);
    u32 frozenX = 0, frozenY = 0;
    measure(50, frozenX, frozenY);
    const auto frozenPixels = half;
    AUREA_CHECK(e.set_vector_blur(*layer, 0.0f));
    measure(50, frozenX, frozenY);
    AUREA_CHECK(frozenPixels == half);
    e.gpu()->destroy_texture(target);
    e.shutdown();
}

AUREA_TEST(Gpu, ThermalReducesPreviewButNotExport) {
    AUREA_REQUIRE_GPU();
    // Optical flow no preview: aparelho crítico = mistura (mais barata); o
    // export (render sem "preview") mantém o movimento de pixels.
    SyntheticConfig cfg;
    cfg.width = 96;
    cfg.height = 54;
    cfg.frameCount = 300;
    cfg.pattern = SyntheticPattern::FastSquare;
    SyntheticFactory factory(cfg);
    Engine e;
    EngineConfig ec;
    ec.backend = new vk::Backend();
    ec.backendConfig.framesInFlight = 2;
    ec.mediaFactory = &factory;
    ec.workerCount = 2;
    ec.disableAutosave = true;
    AUREA_CHECK(e.initialize(ec).ok());
    AUREA_CHECK(e.new_project(96, 54, 30.0, "termico").ok());
    VideoImport imp;
    imp.sourcePath = "sintetico";
    imp.displayName = "clipe";
    auto layer = e.import_video(imp);
    AUREA_CHECK(layer.ok());
    if (!layer.ok()) { e.shutdown(); return; }
    {
        Composition* c = e.project()->timeline().composition(e.project()->timeline().current());
        Layer* l = c->layer(LayerId::unpack(*layer));
        l->speed = 0.5f;
        l->end = FrameIndex{l->start.value + 400};
        c->set_duration(FrameIndex{400});
    }
    AUREA_CHECK(e.set_frame_blend(*layer, 2));
    TextureDesc d;
    d.width = 96;
    d.height = 54;
    d.format = SurfaceFormat::RGBA16F;
    d.renderTarget = true;
    d.transferSrc = true;
    const TextureHandle target = *e.gpu()->create_texture(d);
    std::vector<u16> half(96 * 54 * 4);
    auto sharp = [&](bool preview) {
        Command seek;
        seek.type = CommandType::PlaybackSeek;
        seek.seek.time = tick_at(FrameIndex{101}, 30.0);
        AUREA_CHECK(e.submit_commands(&seek, 1) == 1);
        AUREA_CHECK(e.render_offscreen(target, 96, 54, preview).ok());
        AUREA_CHECK(e.gpu()->read_texture(target, half.data(), 96 * 8).ok());
        u32 full = 0;
        for (u32 x = 0; x < 96; ++x) {
            const f32 v = srgb_encode(half_to_float(half[(27 * 96 + x) * 4])) * 219.0f + 16.0f;
            if (v > 215.0f || v < 40.0f) ++full;
        }
        return full;
    };
    const u32 cool = sharp(true);
    e.set_thermal(3, true);                        // crítico
    const f32 scale = e.preview_heavy_scale();
    const u32 hotPreview = sharp(true);
    const u32 hotExport = sharp(false);
    e.set_thermal(0, false);
    std::printf("    termico: frio %u px nitidos; critico (escala %.2f) preview %u px (mistura), export %u px (movimento)\n", cool, scale, hotPreview,
                hotExport);
    AUREA_CHECK(cool >= 18);
    AUREA_CHECK(scale <= 0.25f);
    AUREA_CHECK(hotPreview < cool / 2);
    AUREA_CHECK(hotExport >= 18);
    e.gpu()->destroy_texture(target);
    e.shutdown();
}

// -----------------------------------------------------------------------------
// Benchmarks (item 109): só com AUREA_BENCH=1 (a suíte normal não paga o custo).
// Tempo de parede por quadro no host; os quadros de vídeo já decodificados
// (o tempo do decoder sintético não entra) e o cache do fluxo desligado.
// -----------------------------------------------------------------------------
namespace {
bool bench_enabled() { const char* v = std::getenv("AUREA_BENCH"); return v && *v == '1'; }

f64 bench_video(u32 w, u32 h, f32 speed, u32 blendMode, u32 frames, bool exportQuality) {
    SyntheticConfig cfg;
    cfg.width = w;
    cfg.height = h;
    cfg.frameCount = 300;
    cfg.pattern = SyntheticPattern::FastSquare;
    SyntheticFactory factory(cfg);
    Engine e;
    EngineConfig ec;
    ec.backend = new vk::Backend();
    ec.backendConfig.framesInFlight = 2;
    ec.mediaFactory = &factory;
    ec.workerCount = 2;
    ec.disableAutosave = true;
    ec.memoryBudgetBytes = 1024ull << 20;
    if (!e.initialize(ec).ok() || !e.new_project(w, h, 30.0, "bench").ok()) return -1;
    VideoImport imp;
    imp.sourcePath = "sintetico";
    auto layer = e.import_video(imp);
    if (!layer.ok()) { e.shutdown(); return -1; }
    {
        Composition* c = e.project()->timeline().composition(e.project()->timeline().current());
        Layer* l = c->layer(LayerId::unpack(*layer));
        l->speed = speed;
        l->end = FrameIndex{l->start.value + 1000};
        c->set_duration(FrameIndex{1000});
    }
    (void)e.set_frame_blend(*layer, blendMode);
    e.set_flow_cache_enabled(false);
    TextureDesc d;
    d.width = w;
    d.height = h;
    d.format = SurfaceFormat::RGBA16F;
    d.renderTarget = true;
    d.transferSrc = true;
    const TextureHandle target = *e.gpu()->create_texture(d);
    f64 total = 0;
    for (u32 i = 0; i < frames; ++i) {
        Command seek;
        seek.type = CommandType::PlaybackSeek;
        seek.seek.time = tick_at(FrameIndex{static_cast<i64>(11 + i * 2 + 1)}, 30.0);   // entre dois quadros da fonte
        e.submit_commands(&seek, 1);
        (void)e.render_offscreen(target, w, h, !exportQuality);   // aquece: decodifica os dois quadros
        const auto t0 = std::chrono::steady_clock::now();
        (void)e.render_offscreen(target, w, h, !exportQuality);
        total += std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - t0).count();
    }
    e.gpu()->destroy_texture(target);
    e.shutdown();
    return total / frames;
}
} // namespace

AUREA_TEST(Gpu, BenchTemporalAndParticles) {
    AUREA_REQUIRE_GPU();
    if (!bench_enabled()) { std::printf("    (pulado: AUREA_BENCH=1 para medir)\n"); return; }
    const f64 a = bench_video(1920, 1080, 0.5f, 1, 12, false);
    const f64 b = bench_video(1920, 1080, 0.2f, 2, 12, false);
    const f64 c = bench_video(3840, 2160, 0.5f, 2, 6, true);
    std::printf("    Temporal A 1080p 50%% mistura: %.2f ms/quadro (%.0f fps)\n", a, 1000.0 / a);
    std::printf("    Temporal B 1080p 20%% optical flow: %.2f ms/quadro (%.0f fps)\n", b, 1000.0 / b);
    std::printf("    Temporal C 4K optical flow (export): %.2f ms/quadro\n", c);
    for (u32 count : {100000u, 500000u, 1000000u}) {
        Scene3DRig rig(1920, 1080);
        auto p = rig.e.add_particles(0);
        if (!p.ok()) continue;
        Composition* comp = rig.e.project()->timeline().composition(rig.e.project()->timeline().current());
        Layer* l = comp->layer(LayerId::unpack(*p));
        l->particles.maxParticles = count;
        l->particles.lifetime = 4.0f;
        l->particles.rate = static_cast<f32>(count) / 4.0f;
        l->particles.startSize = 3.0f;
        l->particles.endSize = 1.0f;
        TextureDesc d;
        d.width = 1920;
        d.height = 1080;
        d.format = SurfaceFormat::RGBA16F;
        d.renderTarget = true;
        d.transferSrc = true;
        const TextureHandle target = *rig.e.gpu()->create_texture(d);
        f64 total = 0;
        for (i64 f = 150; f < 160; ++f) {
            Command seek;
            seek.type = CommandType::PlaybackSeek;
            seek.seek.time = tick_at(FrameIndex{f}, 30.0);
            rig.e.submit_commands(&seek, 1);
            const auto t0 = std::chrono::steady_clock::now();
            (void)rig.e.render_offscreen(target, 1920, 1080);
            total += std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - t0).count();
        }
        rig.e.gpu()->destroy_texture(target);
        std::printf("    Particulas %uk (1080p): %.2f ms/quadro (%.0f fps)\n", count / 1000, total / 10, 10000.0 / total);
    }
}

AUREA_TEST(Gpu, TwoDLayersInSceneOccludeAndAreOccludedByModels) {
    AUREA_REQUIRE_GPU();
    const std::string path = gltf_data("Box.glb");
    if (!file_exists(path)) return;
    // Forma azul ACIMA do modelo na pilha. Atrás dele em profundidade = o
    // modelo tapa; na frente = ela tapa; inclinada atravessando = metade de cada.
    auto run = [&](f32 z, f32 rotY, Image8& out, f32 k = 2.5f) {
        Scene3DRig rig(320, 180);
        ModelImport mi;
        mi.path = path;
        auto m = rig.e.import_model(mi);
        auto s = rig.e.add_shape(10);
        AUREA_CHECK(m.ok() && s.ok());
        Composition* comp = rig.e.project()->timeline().composition(rig.e.project()->timeline().current());
        Layer* sh = comp->layer(LayerId::unpack(*s));
        sh->shape.fillColor = Vec4{0, 0.3f, 1, 1};
        sh->transform.position = Vec3{160, 90, z};
        sh->transform.rotation = Vec3{0, rotY, 0};
        sh->transform.scale = Vec3{k, k, 1};
        out = rig.capture(320);
    };
    auto redAt = [](const Image8& img, u32 x, u32 y) { const u8* p = img.at(x, y); return p[2] > 150 && p[0] < 80; };   // azul da forma
    Image8 behind, front, cross;
    run(150.0f, 0.0f, behind, 8.0f);   // câmera padrão em z = −216; a caixa vai de ~−50 a +50
    run(-100.0f, 0.0f, front);
    run(0.0f, 60.0f, cross);
    // Coluna do meio: quantos pixels vermelhos (a forma cobre o centro nos três casos).
    auto redCount = [&](const Image8& img) { u32 n = 0; for (u32 x = 0; x < 320; ++x) n += redAt(img, x, 90) ? 1 : 0; return n; };
    const u32 rb = redCount(behind), rf = redCount(front), rc = redCount(cross);
    const bool centerHidden = !redAt(behind, 160, 90);
    const bool centerShown = redAt(front, 160, 90);
    std::printf("    camada 2D na cena: atras do modelo %u px azuis (centro escondido %d); na frente %u (centro visivel %d); atravessando %u\n", rb,
                centerHidden ? 1 : 0, rf, centerShown ? 1 : 0, rc);
    AUREA_CHECK(centerHidden);
    AUREA_CHECK(centerShown);
    AUREA_CHECK(rf > rb && rb > 0);   // atrás: só as bordas aparecem em volta da caixa
    AUREA_CHECK(rc > 0 && rc < rf);   // atravessando: parte some dentro do modelo
}



AUREA_TEST(Gpu, RotatedPlaneAlphaDoesNotEraseTheOpaquePlaneBehindIt) {
    AUREA_REQUIRE_GPU();
    Scene s(128, 128);
    const auto blue = s.image(uniform_image(96, 96, 0, 0, 255), 64, 64);
    s.comp->layer(blue)->threeD = true;
    const FloatImage reference = s.render();
    auto pixels = uniform_image(96, 96, 255, 0, 0, 64);
    // Transparent hole and border must not write depth, either.
    for (u32 y = 0; y < 96; ++y) for (u32 x = 0; x < 96; ++x)
        if (x < 8 || y < 8 || x >= 88 || y >= 88 || (x > 40 && x < 56 && y > 40 && y < 56))
            pixels.rgba[(y * 96 + x) * 4 + 3] = 0;
    const auto red = s.image(std::move(pixels), 64, 64);
    s.comp->layer(red)->threeD = true;
    s.comp->layer(red)->transform.position.z = 5;
    for (const f32 angle : {-60.f, 60.f, 120.f}) {
        s.comp->layer(red)->transform.rotation.y = angle;
        const FloatImage crossed = s.render();
        u32 blended = 0, holes = 0, erased = 0;
        for (u32 y = 24; y < 104; ++y) for (u32 x = 24; x < 104; ++x) {
            if (reference.v(x, y).z < .99f) continue;
            const auto p = crossed.v(x, y);
            if (p.x > .1f) { ++blended; if (p.z < .65f) ++erased; }
            if (p.x < .001f && p.z > .99f) ++holes;
        }
        std::printf("    plane angle %.0f: %u blended, %u clear, %u erased background pixels\n", angle, blended, holes, erased);
        AUREA_CHECK(blended > 20u);
        AUREA_CHECK(holes > 100u);
        AUREA_CHECK_EQ(erased, 0u);
    }
    s.comp->layer(blue)->visible = false;
    s.comp->layer(red)->transform.rotation.y = 35;
    s.comp->layer(red)->transform.opacity = .04f; // final alpha ~1%, a visible fade
    const FloatImage fading = s.render();
    f32 energy = 0;
    for (u32 y = 0; y < 128; ++y) for (u32 x = 0; x < 128; ++x) energy += fading.v(x, y).x;
    AUREA_CHECK(energy > 5.f);
}

// Beta 2140: camada 2D virada 3D não reagia à luz ("fica chapada em qualquer
// ângulo"). Como o "aceita luzes" do AE: sem luz na composição o plano sai
// cheio (projeto antigo não escurece); com luz, Lambert pela normal do plano.
AUREA_TEST(Gpu, ThreeDLayerPlaneIsLitByCompositionLights) {
    AUREA_REQUIRE_GPU();
    Scene s(128, 128);
    const auto white = s.image(uniform_image(96, 96, 255, 255, 255), 64, 64);
    Layer* plane = s.comp->layer(white);
    plane->threeD = true;
    const f32 unlit0 = s.render().v(64, 64).x;
    plane->transform.rotation.y = 70;
    const f32 unlit70 = s.render().v(64, 64).x;
    // Luz pontual na frente do centro (a câmera padrão olha para +Z).
    const LayerId lightId = s.comp->add_layer(LayerKind::Light, "luz pontual");
    Layer* light = s.comp->layer(lightId);
    light->start = FrameIndex{0};
    light->end = s.comp->duration();
    light->threeD = true;
    light->light.kind = LightKind::Point;
    light->light.intensity = 1.0f;
    light->light.range = 0.0f;
    light->transform.position = Vec3{64, 64, -100};
    plane->transform.rotation.y = 0;
    // "Aceita luzes" desligado (padrão; projetos do 2138): a luz não toca a
    // camada. Ligado: a camada recebe as luzes da composição.
    const f32 refused = s.render().v(64, 64).x;
    plane->acceptsLights = true;
    const f32 lit0 = s.render().v(64, 64).x;
    plane->transform.rotation.y = 70;
    const f32 lit70 = s.render().v(64, 64).x;
    plane->transform.rotation.y = -70;
    const f32 litMinus70 = s.render().v(64, 64).x;
    // Luz atrás do plano: a face vista fica no escuro.
    plane->transform.rotation.y = 0;
    light->transform.position = Vec3{64, 64, 100};
    const f32 behind = s.render().v(64, 64).x;
    // Spot apontado para o plano (+Z) e depois desviado: fora do cone apaga.
    light->transform.position = Vec3{64, 64, -100};
    light->light.kind = LightKind::Spot;
    light->light.coneAngle = 40.0f;
    const f32 spotOn = s.render().v(64, 64).x;
    light->transform.rotation.y = 60;
    const f32 spotOff = s.render().v(64, 64).x;
    std::printf("    plano 3D: sem luz %.3f / %.3f (70 graus); ponto %.3f de frente, %.3f a 70, %.3f a -70, %.3f atras; spot %.3f, fora do cone %.3f\n",
                unlit0, unlit70, lit0, lit70, litMinus70, behind, spotOn, spotOff);
    AUREA_CHECK(unlit0 > .95f && unlit70 > .95f);   // sem luz: cheio, como antes
    AUREA_CHECK(refused > .95f);                    // não aceita luzes: igual ao sem luz
    AUREA_CHECK(lit0 > .9f);                        // de frente: cor cheia
    AUREA_CHECK(lit70 < lit0 * .6f && lit70 > .1f); // cos 70 ≈ 0,34
    AUREA_CHECK(litMinus70 < lit0 * .6f);
    AUREA_CHECK(behind < .05f);
    AUREA_CHECK(spotOn > .9f);
    AUREA_CHECK(spotOff < .05f);
}

AUREA_TEST(Gpu, ZoomingANullZoomsItsModelUniformly) {
    AUREA_REQUIRE_GPU();
    const std::string path = gltf_data("DamagedHelmet.glb");
    if (!file_exists(path)) return;
    // Nulo com escala 2 (a UI só mexe em X/Y) = o próprio modelo com escala 2:
    // zoom de verdade, sem achatar a profundidade.
    Image8 viaNull, direct;
    {
        Scene3DRig rig(320, 180);
        ModelImport mi;
        mi.path = path;
        auto m = rig.e.import_model(mi);
        auto n = rig.e.add_null(false);
        AUREA_CHECK(m.ok() && n.ok());
        Composition* comp = rig.e.project()->timeline().composition(rig.e.project()->timeline().current());
        Layer* model = comp->layer(LayerId::unpack(*m));
        model->transform.rotation = Vec3{0, 35, 0};
        set_parent(rig.e, *m, *n);
        comp->layer(LayerId::unpack(*n))->transform.scale = Vec3{1.6f, 1.6f, 1};
        viaNull = rig.capture(320);
    }
    {
        Scene3DRig rig(320, 180);
        ModelImport mi;
        mi.path = path;
        auto m = rig.e.import_model(mi);
        AUREA_CHECK(m.ok());
        Composition* comp = rig.e.project()->timeline().composition(rig.e.project()->timeline().current());
        Layer* model = comp->layer(LayerId::unpack(*m));
        model->transform.rotation = Vec3{0, 35, 0};
        model->transform.scale = Vec3{1.6f, 1.6f, 1};
        direct = rig.capture(320);
    }
    f64 sum = 0;
    for (usize i = 0; i < viaNull.rgba.size() && i < direct.rgba.size(); ++i) sum += std::abs(viaNull.rgba[i] - direct.rgba[i]);
    const f64 mean = sum / static_cast<f64>(std::max<usize>(1, viaNull.rgba.size()));
    std::printf("    zoom pelo nulo vs escala do modelo: diferenca media %.3f, maxima %u\n", mean, max_diff(viaNull, direct));
    AUREA_CHECK(mean < 0.5);
}

AUREA_TEST(Gpu, GpuTextIsSharpScalesAndStrokes) {
    AUREA_REQUIRE_GPU();
    Scene3DRig rig(640, 360);
    auto t = rig.e.add_text("Aurea Glifo");
    AUREA_CHECK(t.ok());
    if (!t.ok()) return;
    Composition* comp = rig.e.project()->timeline().composition(rig.e.project()->timeline().current());
    Layer* l = comp->layer(LayerId::unpack(*t));
    l->text.size = 80;
    l->text.color = Vec4{1, 1, 1, 1};
    const Image8 plain = rig.capture(640);
    l->text.strokeWidth = 4;
    l->text.strokeColor = Vec4{1, 0, 0, 1};
    const Image8 stroked = rig.capture(640);
    l->text.strokeWidth = 0;
    l->transform.scale = Vec3{3, 3, 1};           // ampliado: o SDF continua nítido (sem rasterizar de novo)
    const Image8 big = rig.capture(640);
    auto count = [](const Image8& img, auto pred) { u32 n = 0; for (usize i = 0; i + 3 < img.rgba.size(); i += 4) n += pred(&img.rgba[i]) ? 1u : 0u; return n; };
    const u32 white = count(plain, [](const u8* p) { return p[0] > 200 && p[1] > 200 && p[2] > 200; });
    const u32 red = count(stroked, [](const u8* p) { return p[0] > 200 && p[1] < 60 && p[2] < 60; });
    // Borda ampliada: pixels de transição (nem fundo nem branco) por pixel de borda — nítido = poucos.
    const u32 edgeBig = count(big, [](const u8* p) { return p[0] > 30 && p[0] < 225; });
    const u32 fullBig = count(big, [](const u8* p) { return p[0] >= 225; });
    std::printf("    texto GPU: %u px brancos; contorno %u px vermelhos; ampliado 3x: %u cheios, %u de transicao (%.2f)\n", white, red, fullBig,
                edgeBig, static_cast<f64>(edgeBig) / std::max(1u, fullBig));
    AUREA_CHECK(white > 3000);
    AUREA_CHECK(red > 1500);
    AUREA_CHECK(fullBig > white * 4);
    AUREA_CHECK(edgeBig * 5 < fullBig);
}

AUREA_TEST(Gpu, TextBackgroundAndShadowRender) {
    AUREA_REQUIRE_GPU();
    Scene3DRig rig(640, 360);
    auto t = rig.e.add_text("Legenda");
    AUREA_CHECK(t.ok());
    if (!t.ok()) return;
    Composition* comp = rig.e.project()->timeline().composition(rig.e.project()->timeline().current());
    Layer* l = comp->layer(LayerId::unpack(*t));
    l->text.size = 70;
    const Image8 plain = rig.capture(640);
    l->text.background = true;
    l->text.backgroundColor = Vec4{0.1f, 0.2f, 0.9f, 1};
    const Image8 bg = rig.capture(640);
    l->text.background = false;
    l->text.shadow = true;
    l->text.shadowColor = Vec4{1, 0, 0, 1};
    l->text.shadowOffset = Vec2{8, 8};
    const Image8 sh = rig.capture(640);
    auto count = [](const Image8& img, auto pred) { u32 n = 0; for (usize i = 0; i + 3 < img.rgba.size(); i += 4) n += pred(&img.rgba[i]) ? 1u : 0u; return n; };
    const u32 blue = count(bg, [](const u8* p) { return p[2] > 150 && p[0] < 80; });
    const u32 red = count(sh, [](const u8* p) { return p[0] > 150 && p[1] < 80; });
    const u32 whitePlain = count(plain, [](const u8* p) { return p[0] > 200 && p[1] > 200 && p[2] > 200; });
    const u32 whiteShadow = count(sh, [](const u8* p) { return p[0] > 200 && p[1] > 200 && p[2] > 200; });
    std::printf("    fundo %u px azuis; sombra %u px vermelhos; texto branco %u -> %u com sombra (por cima)\n", blue, red, whitePlain, whiteShadow);
    AUREA_CHECK(blue > 10000);
    AUREA_CHECK(red > 1000);
    AUREA_CHECK(whiteShadow * 10 > whitePlain * 8);   // a sombra fica ATRÁS do texto
}

AUREA_TEST(Gpu, TextOutlineKeepsNeighborFillsAndAnimatedMargins) {
    AUREA_REQUIRE_GPU();
    Scene3DRig rig(640, 360);
    auto id = rig.e.add_text("AVAVA");
    AUREA_CHECK(id.ok());
    if (!id.ok()) return;
    auto* comp = rig.e.project()->timeline().composition(rig.e.project()->timeline().current());
    auto* layer = comp->layer(LayerId::unpack(*id));
    layer->text.size = 100;
    layer->text.tracking = -80;
    layer->text.color = {1, 1, 1, 1};
    layer->text.strokeColor = {1, 0, 0, 1};
    // Reproduce the atlas occupancy of the preceding text tests when this
    // regression runs alone as well. A is inserted early and V only below;
    // absolute atlas UV interpolation used to change the two V edge pixels.
    const auto font = text::default_font();
    AUREA_CHECK(font != nullptr);
    if (!font) return;
    for (const char* content : {"Aurea", "Aurea\nEditor", "Texto Aurea", "AUREA", "Aurea Glifo", "Legenda"}) {
        TextData warmup = layer->text;
        warmup.content = content;
        text::TextLayout layout;
        AUREA_CHECK(text::layout_quads(*font, warmup, 2.f, layout));
    }
    auto stroke = [&](f32 width) {
        Command cmd; cmd.type = CommandType::TextSetStrokeWidth;
        cmd.text_stroke_width.layer = LayerId::unpack(*id);
        cmd.text_stroke_width.width = width;
        AUREA_CHECK(rig.e.apply_command(cmd).ok());
    };
    stroke(0);
    const Image8 plain = rig.capture(640);
    stroke(18);
    const Image8 outlined = rig.capture(640);
    u32 white = 0, overwritten = 0;
    for (usize p = 0; p + 3 < plain.rgba.size(); p += 4) {
        if (plain.rgba[p + 1] < 250) continue;
        ++white;
        if (outlined.rgba[p + 1] < 240) ++overwritten;
    }
    std::printf("    outline: %u filled pixels, %u overwritten by adjacent stroke\n", white, overwritten);
    AUREA_CHECK(white > 1000);
    AUREA_CHECK(overwritten < white / 100);

    // A uniform text animator must have the same margin as a static outline.
    stroke(0);
    TextAnimator animator;
    animator.props = kTextPropStrokeWidth;
    animator.strokeWidth = 18;
    layer->text.animators.push_back(animator);
    const Image8 animated = rig.capture(640);
    // Inspect only after all original captures; diagnostics must not prepare
    // an extra renderer frame or change atlas state between those captures.
    text::TextLayout atlasLayout;
    if (text::layout_quads(*font, layer->text, 20.f, atlasLayout) && atlasLayout.quads.size() >= 2) {
        const auto& a = atlasLayout.quads[0];
        const auto& v = atlasLayout.quads[1];
        std::printf("    outline atlas: A %.8f %.8f, V %.8f %.8f\n", a.u0, a.v0, v.u0, v.v0);
    }
    Image8 difference = outlined;
    u32 changed = 0, x0 = outlined.width, y0 = outlined.height, x1 = 0, y1 = 0;
    u32 maxX = 0, maxY = 0, largest = 0;
    for (u32 y = 0; y < outlined.height; ++y) for (u32 x = 0; x < outlined.width; ++x) {
        const usize p = (static_cast<usize>(y) * outlined.width + x) * 4;
        u32 delta = 0;
        for (u32 channel = 0; channel < 3; ++channel) {
            const u32 d = static_cast<u32>(std::abs(int(outlined.rgba[p + channel]) - int(animated.rgba[p + channel])));
            difference.rgba[p + channel] = static_cast<u8>(std::min(255u, d * 8));
            delta = std::max(delta, d);
        }
        difference.rgba[p + 3] = 255;
        if (delta > largest) { largest = delta; maxX = x; maxY = y; }
        if (delta > 2) { ++changed; x0 = std::min(x0, x); y0 = std::min(y0, y); x1 = std::max(x1, x); y1 = std::max(y1, y); }
    }
    const auto* staticPixel = outlined.at(maxX, maxY);
    const auto* animatedPixel = animated.at(maxX, maxY);
    std::printf("    outline difference: max %u at %u,%u static %u,%u,%u animated %u,%u,%u; %u pixels >2, bounds %u,%u..%u,%u\n",
        largest, maxX, maxY, staticPixel[0], staticPixel[1], staticPixel[2], animatedPixel[0], animatedPixel[1], animatedPixel[2],
        changed, x0, y0, x1, y1);
    AUREA_CHECK_MSG(max_diff(outlined, animated) <= 2, "animated outline clipped at the text layer bounds");
    (void)write_png("build/text-outline-regression.png", outlined);
    (void)write_png("build/text-outline-animated.png", animated);
    (void)write_png("build/text-outline-difference-x8.png", difference);
}

AUREA_TEST(Gpu, TextOutlineSmallSpanDoesNotBecomeSolidRectangle) {
    AUREA_REQUIRE_GPU();
    Scene3DRig rig(320, 180);
    auto id = rig.e.add_text("O");
    AUREA_CHECK(id.ok());
    if (!id.ok()) return;
    auto* comp = rig.e.project()->timeline().composition(rig.e.project()->timeline().current());
    auto* layer = comp->layer(LayerId::unpack(*id));
    layer->text.size = 100;
    TextSpan span; span.start = 0; span.end = 1; span.scale = .25f;
    layer->text.spans.push_back(span);
    layer->text.color = {1, 1, 1, 1};
    layer->text.strokeColor = {1, 0, 0, 1};
    Command stroke; stroke.type = CommandType::TextSetStrokeWidth;
    stroke.text_stroke_width.layer = LayerId::unpack(*id);
    stroke.text_stroke_width.width = 20;
    AUREA_CHECK(rig.e.apply_command(stroke).ok());
    const Image8 outlined = rig.capture(320);
    int x0 = 320, y0 = 180, x1 = 0, y1 = 0;
    for (u32 y = 0; y < outlined.height; ++y) for (u32 x = 0; x < outlined.width; ++x) {
        if (outlined.at(x, y)[0] < 128) continue;
        x0 = std::min(x0, int(x)); y0 = std::min(y0, int(y));
        x1 = std::max(x1, int(x)); y1 = std::max(y1, int(y));
    }
    AUREA_CHECK(x1 > x0 && y1 > y0);
    if (x1 > x0 && y1 > y0) {
        u32 corners = 0;
        for (int dy = 0; dy < 3; ++dy) for (int dx = 0; dx < 3; ++dx) {
            corners += outlined.at(x0 + dx, y0 + dy)[0] > 128;
            corners += outlined.at(x1 - dx, y0 + dy)[0] > 128;
            corners += outlined.at(x0 + dx, y1 - dy)[0] > 128;
            corners += outlined.at(x1 - dx, y1 - dy)[0] > 128;
        }
        std::printf("    outline: %u of 36 corner pixels filled\n", corners);
        AUREA_CHECK(corners < 18);
    }
    (void)write_png("build/text-outline-small-span.png", outlined);
}

AUREA_TEST(Gpu, ParticleWorldModesSurviveReverseSeekAndReopen) {
    AUREA_REQUIRE_GPU();
    for (u32 preset : {10u, 11u, 12u, 13u, 14u, 15u, 16u, 17u, 18u}) {
        Scene3DRig rig(640, 360);
        auto id = rig.e.add_particles(preset);
        AUREA_CHECK(id.ok());
        auto* project = rig.e.project();
        auto* comp = project->timeline().composition(project->timeline().current());
        auto* layer = comp->layer(LayerId::unpack(*id));
        AUREA_CHECK(layer->threeD);
        AUREA_CHECK_EQ(layer->particles.emitterType, preset < 14 ? preset : preset == 17 ? 11u : 13u);
        AUREA_CHECK(layer->particles.maxParticles <= 12000);
        auto seek = [&](i64 frame) {
            Command cmd; cmd.type = CommandType::PlaybackSeek;
            cmd.seek.time = tick_at(FrameIndex{frame}, 30.0);
            AUREA_CHECK(rig.e.apply_command(cmd).ok());
        };
        seek(15);
        const auto before = rig.capture(640);
        AUREA_CHECK(coverage(before) > .00001f);
        seek(90); (void)rig.capture(640); seek(15);
        AUREA_CHECK(max_diff(before, rig.capture(640)) <= 1);
        const std::string path = std::string(std::getenv("TEMP") ? std::getenv("TEMP") : ".") + "/aurea_particle_world.aurea";
        AUREA_CHECK(rig.e.save_project(path.c_str()).ok());
        AUREA_CHECK(rig.e.load_project(path.c_str()).ok());
        seek(15);
        AUREA_CHECK(max_diff(before, rig.capture(640)) <= 1);
        std::printf("    Particle World %u: coverage %.6f\n", preset, coverage(before));
        (void)write_png("build/particle-world-" + std::to_string(preset) + ".png", before);
        if (preset == 18) {
            seek(120);
            AUREA_CHECK(write_png("build/prompt03/purple-crystals.png", rig.capture(640)));
        }
        std::remove(path.c_str());
    }
}

AUREA_TEST(Gpu, TextAnimationReferenceSamples) {
    const char* configured = std::getenv("AUREA_TEXT_REFERENCE_MATRIX");
    if (!configured || !*configured) return;
    AUREA_REQUIRE_GPU();
    const std::filesystem::path file(configured);
    std::ifstream manifest(file, std::ios::binary);
    AUREA_CHECK(manifest.good());
    if (!manifest) return;
    const std::string raw((std::istreambuf_iterator<char>(manifest)), std::istreambuf_iterator<char>());
    json::Value matrix;
    AUREA_CHECK(json::parse(raw, matrix) && matrix.is_array());
    if (!matrix.is_array()) return;
    Scene3DRig rig;
    const char* fontPath = std::getenv("AUREA_TEXT_REFERENCE_FONT");
    if (fontPath && *fontPath) text::set_default_font_path(fontPath);
    for (const auto& row : matrix.array) {
        const auto* id = row.get("id");
        const auto* width = row.get("width");
        const auto* height = row.get("height");
        const auto* fps = row.get("fps");
        const auto* frames = row.get("frames");
        if (!id || !id->is_number() || !width || !width->is_number() || !height || !height->is_number() ||
            !fps || !fps->is_number() || !frames || !frames->is_array() || frames->array.empty()) {
            AUREA_CHECK_MSG(false, "invalid text comparison entry");
            continue;
        }
        const std::string stem = std::to_string(static_cast<u32>(id->number));
        std::ifstream demo(file.parent_path() / (stem + ".jsx"), std::ios::binary);
        AUREA_CHECK_MSG(demo.good(), stem.c_str());
        if (!demo) continue;
        const std::string source((std::istreambuf_iterator<char>(demo)), std::istreambuf_iterator<char>());
        const Status fresh = rig.e.new_project(static_cast<u32>(width->number), static_cast<u32>(height->number),
                                               fps->number, nullptr);
        AUREA_CHECK_MSG(fresh.ok(), stem.c_str());
        if (!fresh.ok()) continue;
        auto& timeline = rig.e.project()->timeline();
        Composition* comp = timeline.composition(timeline.current());
        comp->set_duration(FrameIndex{static_cast<i64>(frames->array.back().number) + 2});
        const auto imported = rig.e.import_ae_data(source, stem + ".jsx", 0);
        std::printf("    %s: %u layer(s), %u animators, %u keyframes, %zu unsupported\n",
                    stem.c_str(), imported.layers, imported.animators, imported.keyframes, imported.skipped.size());
        if (!imported.ok || !imported.layers) {
            std::printf("      import: %s\n", imported.message.c_str());
            continue;
        }
        for (const auto& item : imported.skipped)
            std::printf("      line %u: %s (%s)\n", item.line, item.name.c_str(), item.reason.c_str());
        for (const auto& frame : frames->array) {
            const FrameIndex index{static_cast<i64>(frame.number)};
            Command command;
            command.type = CommandType::PlaybackSeek;
            command.seek.time = tick_at(index, fps->number);
            AUREA_CHECK(rig.e.apply_command(command).ok());
            const Image8 image = rig.capture(480);
            const auto output = file.parent_path() / (stem + "-" + std::to_string(index.value) + ".png");
            AUREA_CHECK_MSG(write_png(output.string(), image), stem.c_str());
        }
    }
    if (fontPath && *fontPath) text::set_default_font_path({});
}

AUREA_TEST(Gpu, TitleMotionPresetsAnimateAndUndoAsOneEdit) {
    AUREA_REQUIRE_GPU();
    const char* fontPath = std::getenv("AUREA_TEXT_REFERENCE_FONT");
    if (fontPath && *fontPath) text::set_default_font_path(fontPath);
    Scene3DRig rig(640, 360);
    for (u32 i = 0; i < 7; ++i) {
        AUREA_CHECK(rig.e.new_project(640, 360, 30, nullptr).ok());
        const auto textId = rig.e.add_text("AUREA MOTION");
        AUREA_CHECK(textId.ok());
        if (!textId.ok()) continue;
        auto& timeline = rig.e.project()->timeline();
        Composition* comp = timeline.composition(timeline.current());
        comp->set_duration(FrameIndex{150});
        const auto id = LayerId::unpack(*textId);
        comp->layer(id)->end = FrameIndex{150};
        const auto baseline = rig.capture(640);
        const std::string preset = std::to_string(i + 1100);
        const bool applied = rig.e.apply_text_preset(*textId, i + 1100);
        AUREA_CHECK_MSG(applied, preset.c_str());
        if (!applied) continue;
        comp = timeline.composition(timeline.current());
        AUREA_CHECK_EQ(comp->layers().count(), i < 2 ? 1u : 2u);
        AUREA_CHECK(comp->layer(id)->text.content == "AUREA MOTION");
        if (i >= 2 && i <= 5) AUREA_CHECK_EQ(comp->layer(id)->masks.size(), 1u);
        auto render = [&](i64 frame) {
            Command seek;
            seek.type = CommandType::PlaybackSeek;
            seek.seek.time = tick_at(FrameIndex{frame}, 30.0);
            AUREA_CHECK(rig.e.apply_command(seek).ok());
            return rig.capture(640);
        };
        const auto first = render(0);
        const auto middle = render(50);
        const auto last = render(119);
        AUREA_CHECK_MSG(std::max({coverage(first), coverage(middle), coverage(last)}) > .001f, preset.c_str());
        AUREA_CHECK_MSG(std::max(max_diff(first, middle), max_diff(middle, last)) > 16, preset.c_str());
        if (i == 2 || i == 4) {
            AUREA_CHECK_MSG(coverage(first) < coverage(baseline) * .5f, preset.c_str());
            AUREA_CHECK_MSG(max_diff(baseline, last) <= 2, preset.c_str());
        }
        if (i == 3) AUREA_CHECK_MSG(coverage(last) == 0, preset.c_str());
        Command undo;
        undo.type = CommandType::Undo;
        AUREA_CHECK(rig.e.apply_command(undo).ok());
        comp = timeline.composition(timeline.current());
        AUREA_CHECK_EQ(comp->layers().count(), 1u);
        AUREA_CHECK(comp->layer(id)->masks.empty() && comp->layer(id)->layerAnimators.empty()
                    && comp->layer(id)->text.animators.empty());
    }
    if (fontPath && *fontPath) text::set_default_font_path({});
}

AUREA_TEST(Gpu, JuanPresetsRenderAndKeepExpressionsAfterReopen) {
    AUREA_REQUIRE_GPU();
    for (u32 preset = 11; preset < text::kTextPresetCount; ++preset) {
        Scene3DRig rig(1920, 1080);
        auto id = rig.e.add_text("AUREA JUAN TEST");
        AUREA_CHECK(id.ok());
        AUREA_CHECK(rig.e.apply_text_preset(*id, preset));
        auto seek = [&](i64 frame) {
            Command command;
            command.type = CommandType::PlaybackSeek;
            command.seek.time = tick_at(FrameIndex{frame}, 30.0);
            AUREA_CHECK(rig.e.apply_command(command).ok());
        };
        // The pack presets (19+) include an exit shortly after their one-second
        // entry. Sample the entry endpoint before checking the saved animation.
        seek(preset >= 19 ? 30 : 60);
        const auto settled = rig.capture(640);
        AUREA_CHECK(coverage(settled) > .00001f);
        if (preset == 20 || preset == 21 || preset == 24) {
            seek(60);
            AUREA_CHECK(coverage(rig.capture(640)) < .00001f);
        }
        seek(12);
        const auto before = rig.capture(640);
        const std::string path = std::string(std::getenv("TEMP") ? std::getenv("TEMP") : ".") + "/aurea_juan_roundtrip.aurea";
        AUREA_CHECK(rig.e.save_project(path.c_str()).ok());
        AUREA_CHECK(rig.e.load_project(path.c_str()).ok());
        seek(12);
        const auto after = rig.capture(640);
        const u32 difference = max_diff(before, after);
        std::printf("    Juan %u: coverage %.6f, reopened difference %u\n", preset, coverage(settled), difference);
        AUREA_CHECK(difference <= 3);
        std::remove(path.c_str());
    }
}

/// 1.0.8 ("adicione aqueles presets de texto de novo que eram do Juan"): os 8
/// presets do Juan (11..18, JuanTextPresets.inc) voltaram à UI do texto 2D.
/// Cada um cria animadores numa camada de texto 2D e o desenho muda com o tempo.
AUREA_TEST(Gpu, JuanPresetsRestoredAnimate2DTextOverTime) {
    AUREA_REQUIRE_GPU();
    for (u32 preset = 11; preset <= 18; ++preset) {
        Scene3DRig rig(960, 540);
        auto id = rig.e.add_text("AUREA JUAN 108");
        AUREA_CHECK(id.ok());
        AUREA_CHECK(rig.e.apply_text_preset(*id, preset));
        Composition* comp = rig.e.project()->timeline().composition(rig.e.project()->timeline().current());
        const Layer* layer = comp->layer(LayerId::unpack(*id));
        AUREA_CHECK(layer != nullptr && layer->kind == LayerKind::Text);
        const u32 count = rig.e.query_text_animators(*id, nullptr, 0);
        AUREA_CHECK(count >= 1u && count == layer->text.animators.size());
        bool driven = false;
        for (u32 i = 0; i < layer->tracks.size(); ++i)
            driven |= layer->tracks.at(i).property == TrackProperty::TextAnimParam && layer->tracks.at(i).animated();
        AUREA_CHECK(driven);
        auto seek = [&](i64 frame) {
            Command command;
            command.type = CommandType::PlaybackSeek;
            command.seek.time = tick_at(FrameIndex{frame}, 30.0);
            AUREA_CHECK(rig.e.apply_command(command).ok());
        };
        Image8 previous;
        u32 changes = 0, largest = 0;
        for (i64 frame : {0, 3, 6, 9, 12, 18, 24, 36, 60}) {
            seek(frame);
            Image8 now = rig.capture(480);
            if (!previous.rgba.empty()) {
                const u32 diff = max_diff(previous, now);
                largest = std::max(largest, diff);
                if (diff > 24) ++changes;
            }
            previous = std::move(now);
        }
        const f32 settled = coverage(previous);
        std::printf("    Juan %u (%s): %u animadores, %u mudanças (máx %u), cobertura final %.5f\n", preset,
                    text::text_preset_name(preset), count, changes, largest, settled);
        AUREA_CHECK(changes >= 1u);
        AUREA_CHECK(settled > .00001f);
    }
}

AUREA_TEST(Gpu, TextAnimatorTypewriterPerCharRotationAndMotionBlur) {
    AUREA_REQUIRE_GPU();
    Scene3DRig rig(640, 360);
    auto tid = rig.e.add_text("Texto Aurea");
    AUREA_CHECK(tid.ok());
    auto seek = [&](i64 f) {
        Command s;
        s.type = CommandType::PlaybackSeek;
        s.seek.time = tick_at(FrameIndex{f}, 30.0);
        AUREA_CHECK(rig.e.apply_command(s).ok());
    };
    const Box8 full = lit_box(rig.capture(640));
    const f32 cov0 = coverage(rig.capture(640));
    // Typewriter (preset 8): nada no começo, metade no meio, tudo no fim.
    AUREA_CHECK(rig.e.apply_text_preset(*tid, 8));
    seek(0);
    const f32 c0 = coverage(rig.capture(640));
    seek(15);
    const Image8 mid = rig.capture(640);
    const f32 c15 = coverage(mid);
    const Box8 bmid = lit_box(mid);
    seek(40);
    const f32 c40 = coverage(rig.capture(640));
    std::printf("    typewriter: cobertura %.4f -> %.4f -> %.4f (texto %.4f), meio x %u..%u de %u..%u\n", c0, c15, c40, cov0, bmid.x0, bmid.x1,
                full.x0, full.x1);
    AUREA_CHECK(c0 < cov0 * 0.05f);
    AUREA_CHECK(c15 > cov0 * 0.25f && c15 < cov0 * 0.75f);
    AUREA_CHECK(std::fabs(c40 - cov0) < cov0 * 0.02f);
    AUREA_CHECK(bmid.x0 <= full.x0 + 2 && bmid.x1 < full.x1 - 40);   // revela da esquerda

    // 3D por caractere: rotação X de 60° achata a altura das letras (~cos 60°).
    Composition* comp = rig.e.project()->timeline().composition(rig.e.project()->timeline().current());
    Layer* l = comp->layer(LayerId::unpack(*tid));
    l->tracks.remove_if([](const Track& t) { return t.property == TrackProperty::TextAnimParam; });
    l->text.animators.clear();
    const i32 ai = rig.e.add_text_animator(*tid, kTextPropRotation);
    AUREA_CHECK_EQ(ai, 0);
    AUREA_CHECK(rig.e.set_text_anim_param(*tid, 0, text::kRotX, 60.0f));
    const Box8 rx = lit_box(rig.capture(640));
    std::printf("    rotacao X 60: altura %u de %u, largura %u de %u\n", rx.h(), full.h(), rx.w(), full.w());
    AUREA_CHECK(rx.h() < full.h() * 0.7f && rx.h() > full.h() * 0.35f);
    AUREA_CHECK(rx.w() + 6 >= full.w());

    // Desfoque de movimento POR LETRA: posição X animada 20 px/quadro.
    AUREA_CHECK(rig.e.remove_text_animator(*tid, 0));
    AUREA_CHECK(rig.e.add_text_animator(*tid, kTextPropPosition) == 0);
    AUREA_CHECK(rig.e.set_text_anim_param(*tid, 0, text::kPosX, 100.0f));
    const Box8 st100 = lit_box(rig.capture(640));
    AUREA_CHECK(st100.x0 >= full.x0 + 98 && st100.x0 <= full.x0 + 102);   // margem maior, texto no lugar
    AUREA_CHECK(rig.e.set_text_anim_param(*tid, 0, text::kPosX, 0.0f));
    seek(10);
    AUREA_CHECK(rig.e.toggle_text_anim_key(*tid, 0, text::kPosX));   // 0 px no quadro 10
    seek(20);
    AUREA_CHECK(rig.e.set_text_anim_param(*tid, 0, text::kPosX, 200.0f));
    // Linear para medir o rastro.
    if (Track* px = l->tracks.find(TrackProperty::TextAnimParam, 0, text::kPosX)) {
        AUREA_CHECK_EQ(px->keys.size(), 2u);
        for (const i64 f : {10, 20}) px->set_interpolation(FrameIndex{f}, Interpolation::Linear, 0, 0, 1, 1);
    }
    seek(15);
    const Box8 sharp = lit_box(rig.capture(640));
    AUREA_CHECK(rig.e.set_motion_blur(*tid, true));
    const Box8 blur = lit_box(rig.capture(640));
    std::printf("    desfoque por letra: %u -> %u px de largura\n", sharp.w(), blur.w());
    AUREA_CHECK(sharp.x0 >= full.x0 + 90 && sharp.x0 <= full.x0 + 110);   // meio caminho (100 px)
    AUREA_CHECK(blur.w() >= sharp.w() + 6 && blur.w() <= sharp.w() + 14);

    // Salvar e reabrir: animadores e keyframes voltam iguais.
    const Image8 before = rig.capture(640);
    const std::string path = std::string(std::getenv("TEMP") ? std::getenv("TEMP") : ".") + "/aurea_teste_animtexto.aurea";
    AUREA_CHECK(rig.e.save_project(path.c_str()).ok());
    AUREA_CHECK(rig.e.load_project(path.c_str()).ok());
    seek(15);
    const u32 reopened = max_diff(before, rig.capture(640));
    std::printf("    reaberto dif %u\n", reopened);
    AUREA_CHECK(reopened <= 3);
    std::remove(path.c_str());
}

// =============================================================================
// 7H — modos de mistura, camada de ajuste, guia e solo
// =============================================================================
namespace {

/// Referência INDEPENDENTE do shader (W3C Compositing and Blending), em cor
/// linear reta. Mesmas regras de faixa do blend.frag: os modos que supõem
/// [0,1] recebem as cores presas; luminância Rec.709.
struct BlendRef {
    static f32 lum(Vec3 c) { return 0.2126f * c.x + 0.7152f * c.y + 0.0722f * c.z; }
    static Vec3 clip(Vec3 c) {
        const f32 l = lum(c);
        const f32 n = std::min({c.x, c.y, c.z}), x = std::max({c.x, c.y, c.z});
        if (n < 0.0f) c = Vec3{l + (c.x - l) * l / (l - n), l + (c.y - l) * l / (l - n), l + (c.z - l) * l / (l - n)};
        if (x > 1.0f) c = Vec3{l + (c.x - l) * (1 - l) / (x - l), l + (c.y - l) * (1 - l) / (x - l), l + (c.z - l) * (1 - l) / (x - l)};
        return c;
    }
    static Vec3 set_lum(Vec3 c, f32 l) { const f32 d = l - lum(c); return clip(Vec3{c.x + d, c.y + d, c.z + d}); }
    static f32 sat(Vec3 c) { return std::max({c.x, c.y, c.z}) - std::min({c.x, c.y, c.z}); }
    static Vec3 set_sat(Vec3 c, f32 s) {
        const f32 mx = std::max({c.x, c.y, c.z}), mn = std::min({c.x, c.y, c.z});
        if (mx - mn <= 1e-6f) return Vec3{0, 0, 0};
        const f32 k = s / (mx - mn);
        return Vec3{(c.x - mn) * k, (c.y - mn) * k, (c.z - mn) * k};
    }
    static f32 ch(BlendMode m, f32 b, f32 s) {
        switch (m) {
            case BlendMode::Subtract: return std::max(b - s, 0.0f);
            case BlendMode::Multiply: return b * s;
            case BlendMode::Darken: return std::min(b, s);
            case BlendMode::Lighten: return std::max(b, s);
            case BlendMode::Difference: return std::fabs(b - s);
            case BlendMode::LinearDodge: return std::min(b + s, 1.0f);
            case BlendMode::LinearBurn: return std::max(b + s - 1.0f, 0.0f);
            default: break;
        }
        b = std::clamp(b, 0.0f, 1.0f);
        s = std::clamp(s, 0.0f, 1.0f);
        auto hard = [](f32 bb, f32 ss) { return ss <= 0.5f ? bb * 2 * ss : bb + (2 * ss - 1) - bb * (2 * ss - 1); };
        switch (m) {
            case BlendMode::Screen: return b + s - b * s;
            case BlendMode::Overlay: return hard(s, b);
            case BlendMode::HardLight: return hard(b, s);
            case BlendMode::Divide: return s <= 1e-6f ? 1.0f : std::min(b / s, 1.0f);
            case BlendMode::VividLight: return s <= 0.5f
                ? (b >= 1 ? 1.0f : (2 * s <= 0 ? 0.0f : 1 - std::min(1.0f, (1 - b) / (2 * s))))
                : (b <= 0 ? 0.0f : (2 * s - 1 >= 1 ? 1.0f : std::min(1.0f, b / (1 - (2 * s - 1)))));
            case BlendMode::ColorDodge: return b <= 0 ? 0.0f : s >= 1 ? 1.0f : std::min(1.0f, b / (1 - s));
            case BlendMode::ColorBurn: return b >= 1 ? 1.0f : s <= 0 ? 0.0f : 1 - std::min(1.0f, (1 - b) / s);
            case BlendMode::SoftLight: {
                if (s <= 0.5f) return b - (1 - 2 * s) * b * (1 - b);
                const f32 d = b <= 0.25f ? ((16 * b - 12) * b + 4) * b : std::sqrt(b);
                return b + (2 * s - 1) * (d - b);
            }
            case BlendMode::Exclusion: {
                // Na cor codificada (sRGB), como o AE: ver blend.frag.
                const f32 eb = srgb_encode(b), es = srgb_encode(s);
                return srgb_decode(std::clamp(eb + es - 2 * eb * es, 0.0f, 1.0f));
            }
            // Omega aparência (P1-5): as fórmulas do cabeçalho do blend.frag.
            case BlendMode::LinearLight: return std::clamp(b + 2 * s - 1, 0.0f, 1.0f);
            case BlendMode::PinLight: return s <= 0.5f ? std::min(b, 2 * s) : std::max(b, 2 * s - 1);
            case BlendMode::SoftOverlay: return (1 - 2 * s) * b * b + 2 * s * b;
            // AE compositing (2026-11-10): as fórmulas do cabeçalho do blend.frag.
            case BlendMode::HardMix: return b + s >= 1.0f ? 1.0f : 0.0f;
            case BlendMode::ClassicColorBurn: return s <= 0 ? 0.0f : std::clamp(1 - (1 - b) / s, 0.0f, 1.0f);
            case BlendMode::ClassicColorDodge: return s >= 1 ? 1.0f : std::clamp(b / (1 - s), 0.0f, 1.0f);
            case BlendMode::ClassicDifference: return std::fabs(b - s);
            default: return s;
        }
    }
    static Vec3 mix(BlendMode m, Vec3 b, Vec3 s) {
        auto c01 = [](Vec3 v) { return Vec3{std::clamp(v.x, 0.0f, 1.0f), std::clamp(v.y, 0.0f, 1.0f), std::clamp(v.z, 0.0f, 1.0f)}; };
        switch (m) {
            case BlendMode::Hue: return set_lum(set_sat(c01(s), sat(c01(b))), lum(c01(b)));
            case BlendMode::Saturation: return set_lum(set_sat(c01(b), sat(c01(s))), lum(c01(b)));
            case BlendMode::Color: return set_lum(c01(s), lum(c01(b)));
            case BlendMode::Luminosity: return set_lum(c01(b), lum(c01(s)));
            // Omega aparência: a cor inteira de menor/maior luminância (sem prender).
            case BlendMode::DarkerColor: return lum(s) < lum(b) ? s : b;
            case BlendMode::LighterColor: return lum(s) > lum(b) ? s : b;
            default: return Vec3{ch(m, b.x, s.x), ch(m, b.y, s.y), ch(m, b.z, s.z)};
        }
    }
};

Vec3 lin3(f32 r, f32 g, f32 b) { return Vec3{srgb_decode(r), srgb_decode(g), srgb_decode(b)}; }

const char* blend_name(BlendMode m) {
    static const char* const k[] = {"Normal", "Add", "Subtract", "Multiply", "Screen", "Overlay", "Darken", "Lighten",
                                    "ColorDodge", "ColorBurn", "HardLight", "SoftLight", "Difference", "Exclusion",
                                    "Hue", "Saturation", "Color", "Luminosity",
                                    "Divide", "VividLight", "LinearDodge", "LinearBurn",
                                    // Omega aparência: Mask/Exclude (recorte, testados à parte) e os cinco novos.
                                    "Mask", "Exclude", "DarkerColor", "LighterColor", "LinearLight", "PinLight",
                                    "SoftOverlay",
                                    // AE compositing: os seis que não são fórmula de cor têm teste próprio (AeCompositingGpu.inl).
                                    "StencilLuma", "SilhouetteLuma", "Dissolve", "DancingDissolve", "HardMix",
                                    "ClassicColorBurn", "ClassicColorDodge", "ClassicDifference", "AlphaAdd", "LuminescentPremul"};
    static_assert(std::size(k) == static_cast<usize>(kLastBlendMode) + 1, "um nome por BlendMode");
    return k[static_cast<u16>(m)];
}

} // namespace

AUREA_TEST(Gpu, EveryBlendModeMatchesTheFormulaPixelForPixel) {
    AUREA_REQUIRE_GPU();
    // Dois pares de cor: o primeiro passa pelos dois ramos de HardLight/Overlay
    // e SoftLight (canais acima e abaixo de 0,5 / 0,25); o segundo tem fonte
    // clara para Dodge/Burn/Screen perto dos limites.
    const f32 pairs[2][6] = {{0.80f, 0.35f, 0.10f, 0.30f, 0.70f, 0.90f},
                             {0.25f, 0.55f, 0.95f, 0.85f, 0.20f, 0.60f}};
    const f32 opacity = 0.6f;
    const f32 tol = 3.0f / 255.0f;
    f32 worst = 0.0f;
    BlendMode worstMode = BlendMode::Normal;
    for (const auto& pc : pairs) {
        const Vec3 cb = lin3(pc[0], pc[1], pc[2]);
        const Vec3 cs = lin3(pc[3], pc[4], pc[5]);
        // Omega aparência: vai até o último modo; Máscara/Excluir recortam o
        // fundo (não são uma fórmula de cor) e têm teste próprio (MaskBlendGpu.inl).
        for (u16 mi = 0; mi <= static_cast<u16>(kLastBlendMode); ++mi) {
            const BlendMode m = static_cast<BlendMode>(mi);
            if (m == BlendMode::Mask || m == BlendMode::Exclude) continue;
            // AE compositing: recorte por luma, dissolver e os utilitários não são uma
            // fórmula B(Cb, Cs) — conferidos à parte em AeCompositingGpu.inl.
            if (blend_is_stencil(m) || m == BlendMode::Dissolve || m == BlendMode::DancingDissolve || m == BlendMode::AlphaAdd
                || m == BlendMode::LuminescentPremul) continue;
            Scene s(64, 64);
            s.solid(64, 64, Vec4{pc[0], pc[1], pc[2], 1}, 32, 32);
            // Camada de cima só no quadrado central (32×32): o canto mostra que
            // o fundo fora dela sai intacto no passe de ping-pong.
            const LayerId top = s.solid(32, 32, Vec4{pc[3], pc[4], pc[5], 1}, 32, 32);
            s.comp->layer(top)->blendMode = m;
            s.comp->layer(top)->transform.opacity = opacity;
            const FloatImage img = s.render();
            Vec3 expect;
            if (m == BlendMode::Normal) {
                expect = Vec3{cs.x * opacity + cb.x * (1 - opacity), cs.y * opacity + cb.y * (1 - opacity), cs.z * opacity + cb.z * (1 - opacity)};
            } else if (m == BlendMode::Add) {
                expect = Vec3{cb.x + cs.x * opacity, cb.y + cs.y * opacity, cb.z + cs.z * opacity};   // B = cb + cs, alfa continua 1
            } else {
                // Fundo opaco (ab = 1): co = as·B + (1 − as)·cb.
                const Vec3 B = BlendRef::mix(m, cb, cs);
                expect = Vec3{opacity * B.x + (1 - opacity) * cb.x, opacity * B.y + (1 - opacity) * cb.y, opacity * B.z + (1 - opacity) * cb.z};
            }
            const Vec4 got = img.v(32, 32);
            const f32 err = std::max({std::fabs(got.x - expect.x), std::fabs(got.y - expect.y), std::fabs(got.z - expect.z), std::fabs(got.w - 1.0f)});
            if (err > worst) { worst = err; worstMode = m; }
            AUREA_CHECK_MSG(err <= tol, blend_name(m));
            if (err > tol) {
                std::printf("\n    %s: obtido (%.4f %.4f %.4f) esperado (%.4f %.4f %.4f)", blend_name(m), got.x, got.y, got.z,
                            expect.x, expect.y, expect.z);
            }
            const Vec4 corner = img.v(4, 4);
            AUREA_CHECK_MSG(near4(corner, Vec4{cb.x, cb.y, cb.z, 1}, tol), blend_name(m));
        }
    }
    std::printf("    %u modos x 2 pares, pior erro %.5f (%.2f/255) em %s ",
                static_cast<u32>(kLastBlendMode) - 1u, worst, worst * 255.0f, blend_name(worstMode));
}

// Omega aparência (área 05): a inclinação chega ao quadro (P0-6) e o
// preenchimento em degradê pinta do início ao fim (P1-4).
AUREA_TEST(Gpu, OmegaSkewShearsTheRenderedLayer) {
    AUREA_REQUIRE_GPU();
    Scene s(64, 64);
    const LayerId sq = s.solid(20, 20, Vec4{1, 1, 1, 1}, 32, 32);   // pivô no centro
    s.comp->layer(sq)->transform.skewX = 45.0f;   // "Inclinação X": cisalha na VERTICAL (LayerSkew.hpp)
    const FloatImage img = s.render();
    // Coluna da direita (x ≈ 41) desce 0,785 × 9 ≈ 7 px; a da esquerda (x ≈ 23) sobe.
    AUREA_CHECK(img.v(41, 47).x > 0.9f);
    AUREA_CHECK(img.v(41, 24).x < 0.1f);
    AUREA_CHECK(img.v(23, 17).x > 0.9f);
    AUREA_CHECK(img.v(23, 40).x < 0.1f);
    // O centro (o pivô) não anda.
    AUREA_CHECK(img.v(32, 32).x > 0.9f);
}

AUREA_TEST(Gpu, OmegaLinearGradientFillGoesFromStartToEnd) {
    AUREA_REQUIRE_GPU();
    Scene s(64, 16);
    const LayerId bar = s.solid(64, 16, Vec4{1, 1, 1, 1}, 32, 8);
    ShapeData& sh = s.comp->layer(bar)->shape;
    sh.fillKind = 1;   // degradê (o retângulo deixa o caminho do "clear")
    sh.gradType = 0;   // linear
    sh.gradColor0 = Vec4{1, 0, 0, 1};
    sh.gradColor1 = Vec4{0, 0, 1, 1};
    sh.gradStart = Vec2{0.0f, 0.5f};
    sh.gradEnd = Vec2{1.0f, 0.5f};
    const FloatImage img = s.render();
    // Mistura na cor linear: t = (x + 0,5) / 64.
    for (const u32 x : {2u, 32u, 61u}) {
        const f32 t = (static_cast<f32>(x) + 0.5f) / 64.0f;
        const Vec4 got = img.v(x, 8);
        AUREA_CHECK_NEAR(got.x, 1.0f - t, 0.03f);
        AUREA_CHECK_NEAR(got.z, t, 0.03f);
        AUREA_CHECK_NEAR(got.y, 0.0f, 0.01f);
    }
    // Radial a partir do centro: o centro é a cor do início, o canto passa da ponta (cor do fim).
    sh.gradType = 1;
    sh.gradStart = Vec2{0.5f, 0.5f};
    sh.gradEnd = Vec2{0.75f, 0.5f};
    const FloatImage radial = s.render();
    AUREA_CHECK(radial.v(32, 8).x > 0.85f);
    AUREA_CHECK(radial.v(1, 1).z > 0.95f);
}

AUREA_TEST(Gpu, ExclusionOverAnImageGradientMatchesTheFormula) {
    AUREA_REQUIRE_GPU();
    // Beta 2140: "a Exclusão não funciona com imagens, usa só algumas cores".
    // Fundo = IMAGEM com degradê horizontal (0..255 em R, invertido em G, B
    // fixo); por cima, branco e cinza em Exclusão. A conta de referência é
    // B + S − 2·B·S por canal na cor codificada; com branco por cima o
    // resultado é o negativo da foto (1 − B), não o fundo quase todo branco
    // da conta no linear.
    const u32 W = 64, H = 16;
    ImagePixels grad = uniform_image(W, H, 0, 0, 0);
    for (u32 y = 0; y < H; ++y)
        for (u32 x = 0; x < W; ++x) {
            const usize i = (static_cast<usize>(y) * W + x) * 4;
            const u8 v = static_cast<u8>(std::lround(x * 255.0 / (W - 1)));
            grad.rgba[i] = v; grad.rgba[i + 1] = static_cast<u8>(255 - v); grad.rgba[i + 2] = 64; grad.rgba[i + 3] = 255;
        }
    const f32 tops[2] = {1.0f, 0.5f};
    for (const f32 top : tops) {
        Scene s(W, H);
        s.image(grad, W * 0.5f, H * 0.5f);
        const LayerId t = s.solid(static_cast<f32>(W), static_cast<f32>(H), Vec4{top, top, top, 1}, W * 0.5f, H * 0.5f);
        s.comp->layer(t)->blendMode = BlendMode::Exclusion;
        const FloatImage img = s.render();
        f32 worst = 0.0f;
        for (u32 x = 2; x < W - 2; x += 3) {
            const f32 er = x / static_cast<f32>(W - 1), eg = 1.0f - er, eb = 64.0f / 255.0f;
            auto ref = [&](f32 e) { return srgb_decode(e + top - 2.0f * e * top); };
            const Vec4 got = img.v(x, H / 2);
            worst = std::max({worst, std::fabs(srgb_encode(got.x) - srgb_encode(ref(er))),
                              std::fabs(srgb_encode(got.y) - srgb_encode(ref(eg))),
                              std::fabs(srgb_encode(got.z) - srgb_encode(ref(eb)))});
        }
        std::printf("    topo %.1f: pior erro %.2f/255 ", top, worst * 255.0f);
        AUREA_CHECK(worst <= 4.0f / 255.0f);
        if (top == 1.0f) {
            // Meio do degradê (cinza médio codificado) continua cinza médio.
            const f32 mid = srgb_encode(img.v(W / 2, H / 2).x);
            AUREA_CHECK(mid > 0.40f && mid < 0.60f);
        }
    }
}

AUREA_TEST(Gpu, BlendModesChainAndLandInTheOffscreenTarget) {
    AUREA_REQUIRE_GPU();
    // Três modos seguidos (ping-pong duas vezes) com uma Normal entre eles e
    // outra no fim: a ordem da pilha é respeitada e o último passe cai no alvo.
    Scene s(32, 32);
    s.solid(32, 32, Vec4{0.5f, 0.5f, 0.5f, 1}, 16, 16);
    const LayerId a = s.solid(32, 32, Vec4{0.8f, 0.4f, 0.2f, 1}, 16, 16);
    s.comp->layer(a)->blendMode = BlendMode::Multiply;
    const LayerId b = s.solid(32, 32, Vec4{0.3f, 0.3f, 0.3f, 1}, 16, 16);
    s.comp->layer(b)->blendMode = BlendMode::Screen;
    const LayerId n = s.solid(8, 8, Vec4{0, 1, 0, 1}, 4, 4);   // Normal no canto
    (void)n;
    const LayerId d = s.solid(32, 32, Vec4{0.1f, 0.9f, 0.5f, 1}, 16, 16);
    s.comp->layer(d)->blendMode = BlendMode::Difference;
    s.comp->layer(d)->transform.opacity = 0.5f;
    const FloatImage img = s.render();
    const Vec3 g = lin3(0.5f, 0.5f, 0.5f), ca = lin3(0.8f, 0.4f, 0.2f), cbb = lin3(0.3f, 0.3f, 0.3f), cd = lin3(0.1f, 0.9f, 0.5f);
    auto step = [](Vec3 base, Vec3 x, f32 op, BlendMode m) {
        const Vec3 B = BlendRef::mix(m, base, x);
        return Vec3{op * B.x + (1 - op) * base.x, op * B.y + (1 - op) * base.y, op * B.z + (1 - op) * base.z};
    };
    Vec3 e = step(g, ca, 1.0f, BlendMode::Multiply);
    e = step(e, cbb, 1.0f, BlendMode::Screen);
    const Vec3 centre = step(e, cd, 0.5f, BlendMode::Difference);
    const Vec3 corner = step(Vec3{0, 1, 0}, cd, 0.5f, BlendMode::Difference);
    AUREA_CHECK(near4(img.v(16, 16), Vec4{centre.x, centre.y, centre.z, 1}, 3.0f / 255.0f));
    AUREA_CHECK(near4(img.v(2, 2), Vec4{corner.x, corner.y, corner.z, 1}, 3.0f / 255.0f));
}

AUREA_TEST(Gpu, AdjustmentLayerAffectsOnlyTheLayersBelow) {
    AUREA_REQUIRE_GPU();
    const Vec3 a = lin3(0.4f, 0.3f, 0.2f), b = lin3(0.2f, 0.6f, 0.3f);
    auto build = [&](Scene& s, f32 opacity) {
        s.solid(64, 64, Vec4{0.4f, 0.3f, 0.2f, 1}, 32, 32);                 // abaixo
        const LayerId adj = s.solid(8, 8, Vec4{1, 0, 1, 1}, 4, 4);          // o conteúdo NÃO aparece
        s.comp->layer(adj)->adjustment = true;
        s.comp->layer(adj)->transform.opacity = opacity;
        s.add_effect(adj, effect_keys::kExposure).params[0].constant.v[0] = 1.0f;   // ×2 linear
        s.solid(16, 16, Vec4{0.2f, 0.6f, 0.3f, 1}, 32, 32);                 // acima
        return adj;
    };
    {
        Scene s(64, 64);
        build(s, 1.0f);
        const FloatImage img = s.render();
        AUREA_CHECK(near4(img.v(60, 60), Vec4{a.x * 2, a.y * 2, a.z * 2, 1}, 0.004f));   // abaixo: exposto
        AUREA_CHECK(near4(img.v(2, 2), Vec4{a.x * 2, a.y * 2, a.z * 2, 1}, 0.004f));     // onde estaria o sólido da camada de ajuste
        AUREA_CHECK(near4(img.v(32, 32), Vec4{b.x, b.y, b.z, 1}, 0.004f));               // acima: intacta
        std::printf("    abaixo %.4f (esperado %.4f), acima %.4f (esperado %.4f) ", img.v(60, 60).x, a.x * 2, img.v(32, 32).y, b.y);
    }
    {
        // Opacidade 50 %: metade do caminho entre o fundo e o fundo exposto.
        Scene s(64, 64);
        build(s, 0.5f);
        const FloatImage img = s.render();
        AUREA_CHECK(near4(img.v(60, 60), Vec4{a.x * 1.5f, a.y * 1.5f, a.z * 1.5f, 1}, 0.004f));
    }
    {
        // Fora do trecho de tempo dela: não faz nada.
        Scene s(64, 64);
        const LayerId adj = build(s, 1.0f);
        s.comp->layer(adj)->end = FrameIndex{10};
        const FloatImage img = s.render(FrameIndex{20});
        AUREA_CHECK(near4(img.v(60, 60), Vec4{a.x, a.y, a.z, 1}, 0.004f));
    }
    {
        // Sem efeito vivo: nenhum passe, e o sólido dela não aparece.
        Scene s(64, 64);
        s.solid(64, 64, Vec4{0.4f, 0.3f, 0.2f, 1}, 32, 32);
        const LayerId adj = s.solid(64, 64, Vec4{1, 0, 1, 1}, 32, 32);
        s.comp->layer(adj)->adjustment = true;
        const FloatImage img = s.render();
        AUREA_CHECK(near4(img.v(32, 32), Vec4{a.x, a.y, a.z, 1}, 0.004f));
    }
}

AUREA_TEST(Gpu, GuideLayerShowsInPreviewButNeverInExport) {
    AUREA_REQUIRE_GPU();
    Scene s(32, 32);
    s.solid(32, 32, Vec4{0.2f, 0.2f, 0.8f, 1}, 16, 16);
    const LayerId g = s.solid(16, 16, Vec4{1, 1, 0, 1}, 16, 16);
    s.comp->layer(g)->guide = true;
    const Vec3 blue = lin3(0.2f, 0.2f, 0.8f);
    const FloatImage preview = s.render(FrameIndex{0}, 1, false);
    const FloatImage exported = s.render(FrameIndex{0}, 1, true);
    AUREA_CHECK(near4(preview.v(16, 16), Vec4{1, 1, 0, 1}, 0.004f));
    AUREA_CHECK(near4(exported.v(16, 16), Vec4{blue.x, blue.y, blue.z, 1}, 0.004f));
}

AUREA_TEST(Gpu, SoloIsolatesLayersInPreviewOnly) {
    AUREA_REQUIRE_GPU();
    Scene s(32, 32);
    const LayerId bottom = s.solid(32, 32, Vec4{0.2f, 0.8f, 0.2f, 1}, 16, 16);
    s.solid(16, 16, Vec4{1, 0, 0, 1}, 16, 16);
    const Vec3 green = lin3(0.2f, 0.8f, 0.2f);
    AUREA_CHECK(near4(s.render().v(16, 16), Vec4{1, 0, 0, 1}, 0.004f));
    s.comp->layer(bottom)->solo = true;
    AUREA_CHECK(near4(s.render().v(16, 16), Vec4{green.x, green.y, green.z, 1}, 0.004f));   // só a de solo
    AUREA_CHECK(near4(s.render(FrameIndex{0}, 1, true).v(16, 16), Vec4{1, 0, 0, 1}, 0.004f));   // export ignora
    // Camada em solo mas oculta não isola nada.
    s.comp->layer(bottom)->visible = false;
    AUREA_CHECK(near4(s.render().v(16, 16), Vec4{1, 0, 0, 1}, 0.004f));
}

// Preset de efeitos (Fase 7F): a camada que recebe o preset renderiza IGUAL à
// camada de onde ele saiu — parâmetros, keyframes (no tempo relativo) e a
// ordem da pilha fazem a ida e volta pelo JSON sem perda.
AUREA_TEST(Gpu, EffectsPresetRendersLikeTheSourceLayer) {
    AUREA_REQUIRE_GPU();
    auto seek = [](Engine& e, i64 f) {
        Command s;
        s.type = CommandType::PlaybackSeek;
        s.seek.time = tick_at(FrameIndex{f}, 30.0);
        AUREA_CHECK(e.apply_command(s).ok());
    };
    auto add_fx = [](Engine& e, u64 layer, const char* key) {
        Command fx;
        fx.type = CommandType::EffectAdd;
        fx.effect_add.layer = LayerId::unpack(layer);
        fx.effect_add.effectType = effect_type_id(key);
        fx.effect_add.index = kInvalidIndex;
        AUREA_CHECK(e.apply_command(fx).ok());
    };
    auto layer_of = [](Engine& e, u64 id) {
        Timeline& tl = e.project()->timeline();
        return tl.composition(tl.current())->layer(LayerId::unpack(id));
    };
    std::string js;
    Image8 source;
    {
        Scene3DRig rig(384, 216);
        const u64 s = *rig.e.add_shape(0);
        add_fx(rig.e, s, effect_keys::kGaussianBlur);
        add_fx(rig.e, s, effect_keys::kTint);
        Layer* l = layer_of(rig.e, s);
        l->shape.fillColor = Vec4{0.9f, 0.8f, 0.2f, 1.0f};
        // Raio animado de 0 a 12 entre os quadros 0 e 20; no 10 vale ~6.
        Track& t = l->tracks.get_or_create(TrackProperty::EffectParam, l->effects[0].id, param_track_key(0, 0));
        t.set(l->local_time(FrameIndex{0}), 0.0f, Interpolation::Linear);
        t.set(l->local_time(FrameIndex{20}), 12.0f, Interpolation::Linear);
        seek(rig.e, 10);
        source = rig.capture(384);
        js = rig.e.save_preset(s, presets::PresetKind::Effects, "Desfoque animado");
    }
    AUREA_CHECK(!js.empty());
    Scene3DRig rig(384, 216);
    const u64 s = *rig.e.add_shape(0);
    layer_of(rig.e, s)->shape.fillColor = Vec4{0.9f, 0.8f, 0.2f, 1.0f};
    seek(rig.e, 10);
    const Image8 plain = rig.capture(384);
    AUREA_CHECK(rig.e.apply_preset(s, js));
    const Image8 applied = rig.capture(384);
    const u32 before = max_diff(source, plain), after = max_diff(source, applied);
    std::printf("    preset de efeitos: dif sem preset %u, com preset %u\n", before, after);
    AUREA_CHECK(before > 20);   // os efeitos mudam a imagem de verdade
    AUREA_CHECK(after <= 1);    // e o preset reproduz a origem
}

// =============================================================================
// Fase 7E — máscaras, track matte e keying
// =============================================================================
namespace {

/// Máscara retangular (px da camada) sem tangentes.
Mask rect_mask(u32 id, f32 x0, f32 y0, f32 x1, f32 y1, MaskOperation op = MaskOperation::Add) {
    Mask m;
    m.id = id;
    m.operation = op;
    m.points = {MaskPoint{Vec2{x0, y0}}, MaskPoint{Vec2{x1, y0}}, MaskPoint{Vec2{x1, y1}}, MaskPoint{Vec2{x0, y1}}};
    return m;
}

/// Camada branca que cobre a composição 1:1 (px da camada = px da composição).
LayerId white_full(Scene& s) {
    return s.solid(static_cast<f32>(s.comp->width()), static_cast<f32>(s.comp->height()), Vec4{1, 1, 1, 1},
                   s.comp->width() * 0.5f, s.comp->height() * 0.5f);
}

} // namespace

AUREA_TEST(Gpu, MaskRectangleCoverageIsPixelExactWithinAntialiasing) {
    AUREA_REQUIRE_GPU();
    Scene s(128, 96);
    const LayerId id = white_full(s);
    s.comp->layer(id)->masks.push_back(rect_mask(0, 20, 16, 100, 80));
    FloatImage img = s.render();
    // Bordas inteiras: dentro 1, fora 0, em todo pixel.
    f32 worst = 0;
    for (u32 y = 0; y < img.height; ++y) {
        for (u32 x = 0; x < img.width; ++x) {
            const f32 want = (x >= 20 && x < 100 && y >= 16 && y < 80) ? 1.0f : 0.0f;
            worst = std::max(worst, std::fabs(img.v(x, y).x - want));
        }
    }
    // Bordas fracionárias: o pixel da borda recebe a área coberta.
    Layer* l = s.comp->layer(id);
    l->masks[0] = rect_mask(0, 20.25f, 16.5f, 100.75f, 80.5f);
    img = s.render();
    const f32 left = img.v(20, 48).x, right = img.v(100, 48).x, top = img.v(60, 16).x, bottom = img.v(60, 80).x;
    const f32 corner = img.v(20, 16).x;
    std::printf("    borda inteira: pior %.4f | fracionaria: esq %.3f dir %.3f topo %.3f base %.3f canto %.3f (area %.3f)\n", worst, left,
                right, top, bottom, corner, 0.75f * 0.5f);
    AUREA_CHECK(worst <= 1.0f / 255.0f + 1e-3f);
    AUREA_CHECK_NEAR(left, 0.75f, 0.01f);
    AUREA_CHECK_NEAR(right, 0.75f, 0.01f);
    AUREA_CHECK_NEAR(top, 0.5f, 0.01f);
    AUREA_CHECK_NEAR(bottom, 0.5f, 0.01f);
    AUREA_CHECK_NEAR(corner, 0.375f, 0.15f);
    AUREA_CHECK_NEAR(img.v(60, 48).x, 1.0f, 0.004f);
    AUREA_CHECK(img.v(10, 48).x < 0.004f);
    // O mesmo bloco na CPU (mask::coverage_at) dá o mesmo número do shader.
    std::vector<Vec4> block;
    f32 start = 0;
    u64 key = 0;
    const u32 n = mask::build_block(*l, 0.0, Vec2{0, 0}, 0.2f, block, start, key);
    AUREA_CHECK_EQ(n, 1u);
    AUREA_CHECK_NEAR(mask::coverage_at(block.data(), n, start, Vec2{20.5f, 48.5f}, 1.0f), left, 0.006f);
    AUREA_CHECK_NEAR(mask::coverage_at(block.data(), n, start, Vec2{20.5f, 16.5f}, 1.0f), corner, 0.006f);
}

AUREA_TEST(Gpu, MaskModesCombineInStackOrder) {
    AUREA_REQUIRE_GPU();
    Scene s(128, 96);
    const LayerId id = white_full(s);
    Layer* l = s.comp->layer(id);
    l->masks = {rect_mask(0, 10, 10, 70, 70), rect_mask(1, 40, 40, 100, 90, MaskOperation::Subtract)};
    auto px = [&](const FloatImage& im, u32 x, u32 y) { return im.v(x, y).x; };
    FloatImage sub = s.render();
    l->masks[1].operation = MaskOperation::Intersect;
    FloatImage inter = s.render();
    l->masks[1].operation = MaskOperation::Difference;
    FloatImage diff = s.render();
    l->masks[1].operation = MaskOperation::None;   // fora da pilha
    FloatImage none = s.render();
    l->masks = {rect_mask(0, 10, 10, 70, 70)};
    l->masks[0].inverted = true;
    l->masks[0].opacity = 0.5f;
    FloatImage inv = s.render();
    std::printf("    subtrair %.2f/%.2f/%.2f  intersectar %.2f/%.2f/%.2f  diferenca %.2f/%.2f/%.2f  invertida 50%% %.3f/%.3f\n",
                px(sub, 20, 20), px(sub, 50, 50), px(sub, 80, 80), px(inter, 20, 20), px(inter, 50, 50), px(inter, 80, 80),
                px(diff, 20, 20), px(diff, 50, 50), px(diff, 80, 80), px(inv, 20, 20), px(inv, 100, 20));
    const f32 t = 0.004f;
    AUREA_CHECK(std::fabs(px(sub, 20, 20) - 1) < t && px(sub, 50, 50) < t && px(sub, 80, 80) < t);
    AUREA_CHECK(px(inter, 20, 20) < t && std::fabs(px(inter, 50, 50) - 1) < t && px(inter, 80, 80) < t);
    AUREA_CHECK(std::fabs(px(diff, 20, 20) - 1) < t && px(diff, 50, 50) < t && std::fabs(px(diff, 80, 80) - 1) < t);
    AUREA_CHECK(std::fabs(px(none, 50, 50) - 1) < t && px(none, 80, 80) < t);
    AUREA_CHECK(px(inv, 20, 20) < t && std::fabs(px(inv, 100, 20) - 0.5f) < t);
}

AUREA_TEST(MaskEdgesGpu, NeutralMaskKeepsProjectedPrecompPixelsAtTheirActualResolution) {
    AUREA_REQUIRE_GPU();
    Scene s(256, 192);
    auto& timeline = s.project.timeline();
    const CompositionId childId = timeline.create_composition("edge detail", 128, 128, 30.);
    auto* child = timeline.composition(childId);
    child->set_background(Color{0, 0, 0, 0});
    child->set_transparent_background(true);
    const LayerId shapeId = child->add_layer(LayerKind::Shape, "slanted shape");
    auto* shape = child->layer(shapeId);
    shape->shape.bounds = Rect{0, 0, 73, 91};
    shape->shape.fillColor = Vec4{1, 1, 1, 1};
    shape->transform.anchor = Vec3{36.5f, 45.5f, 0};
    shape->transform.position = Vec3{64, 64, 0};
    shape->transform.rotation.z = 17;
    // A thin interior cut makes unintended downsampling measurable away from
    // the outer quad as well as on its slanted border.
    shape->masks.push_back(rect_mask(1, 35.25f, -100, 37.25f, 200, MaskOperation::Subtract));
    const LayerId nestedId = s.comp->add_layer(LayerKind::Composition, "projected precomp");
    auto* nested = s.comp->layer(nestedId);
    nested->nested.composition = childId;
    nested->transform.anchor = Vec3{64, 64, 0};
    nested->transform.position = Vec3{128, 96, 0};
    for (const bool projected : {false, true}) for (const u32 denominator : {1u, 2u}) {
        nested->threeD = projected;
        nested->transform.rotation = projected ? Vec3{24, 47, 11} : Vec3{0, 0, 11};
        nested->transform.scale = Vec3{.37f, .37f, 1};
        nested->masks.clear();
        const FloatImage before = s.render(FrameIndex{0}, denominator, true);
        nested->masks.push_back(rect_mask(2, -100, -100, 228, 228));
        const FloatImage masked = s.render(FrameIndex{0}, denominator, true);
        f32 maximum = 0;
        u32 edgePixels = 0;
        for (usize i = 0; i < before.px.size(); i += 4) {
            maximum = std::max(maximum, std::fabs(before.px[i] - masked.px[i]));
            if (before.px[i] > .01f && before.px[i] < .99f) ++edgePixels;
        }
        std::printf("    precomp neutral mask projected=%d denominator=%u: max %.6f, edge pixels %u\n",
                    projected, denominator, maximum, edgePixels);
        AUREA_CHECK(edgePixels > 10);
        AUREA_CHECK(maximum <= .001f);
    }
}

AUREA_TEST(Gpu, MaskFeatherIsAGaussianRampOfTheExpectedWidth) {
    AUREA_REQUIRE_GPU();
    Scene s(192, 96);
    const LayerId id = white_full(s);
    Layer* l = s.comp->layer(id);
    l->masks = {rect_mask(0, 60, -50, 250, 150)};   // só a borda esquerda (x = 60) aparece
    l->masks[0].feather = 24.0f;
    // Posição (px) onde a linha do meio cruza o nível `v`, interpolando.
    auto crossing = [](const FloatImage& im, f32 v) {
        const u32 y = im.height / 2;
        for (u32 x = 1; x < im.width; ++x) {
            const f32 a = im.v(x - 1, y).x, b = im.v(x, y).x;
            if (a < v && b >= v) return static_cast<f32>(x - 1) + 0.5f + (v - a) / std::max(1e-6f, b - a);
        }
        return -1.0f;
    };
    FloatImage img = s.render();
    bool monotone = true;
    for (u32 x = 1; x < img.width; ++x) monotone &= img.v(x, 48).x + 1e-3f >= img.v(x - 1, 48).x;
    const f32 x10 = crossing(img, 0.1f), x50 = crossing(img, 0.5f), x90 = crossing(img, 0.9f);
    // σ = feather/4 (e o antisserrilhado de 1/√12 texel): 10–90 % = 2·1,2816·σ.
    const f32 sigma = std::sqrt(6.0f * 6.0f + 1.0f / 12.0f);
    const f32 expected = 2.0f * 1.28155f * sigma;
    l->masks[0].expansion = 5.0f;
    const f32 x50e = crossing(s.render(), 0.5f);
    std::printf("    feather 24 px: 10-90%% = %.2f px (esperado %.2f), meio em x=%.2f; expansao +5 -> meio em x=%.2f\n", x90 - x10,
                expected, x50, x50e);
    AUREA_CHECK(monotone);
    AUREA_CHECK(std::fabs((x90 - x10) - expected) < 1.0f);
    AUREA_CHECK(std::fabs(x50 - 60.0f) < 0.5f);
    AUREA_CHECK(std::fabs(x50e - 55.0f) < 0.5f);
}

AUREA_TEST(Gpu, AnimatedMaskScalarsReachPixelsAndInvalidateCoverageCache) {
    AUREA_REQUIRE_GPU();
    Scene s(128, 96);
    const LayerId id = white_full(s);
    Layer* l = s.comp->layer(id);
    l->masks.push_back(rect_mask(7, 20, 16, 100, 80));
    for (u32 p = 0; p < 3; ++p) {
        auto& tr = l->tracks.get_or_create(TrackProperty::MaskParam, 7, p);
        (void)tr.set(FrameIndex{0}, p == 2 ? 1.f : 0.f, Interpolation::Linear);
        (void)tr.set(FrameIndex{10}, p == 0 ? 16.f : p == 1 ? 10.f : .5f, Interpolation::Linear);
    }
    const auto before = s.render(FrameIndex{0});
    const auto middle = s.render(FrameIndex{5});
    const auto after = s.render(FrameIndex{10});
    const auto again = s.render(FrameIndex{5});
    AUREA_CHECK_NEAR(before.v(64, 48).x, 1, .01);
    AUREA_CHECK_NEAR(middle.v(64, 48).x, .75, .01);
    AUREA_CHECK_NEAR(after.v(64, 48).x, .5, .01);
    AUREA_CHECK(before.v(16, 48).x < .01);
    AUREA_CHECK(after.v(16, 48).x > .3);
    AUREA_CHECK_NEAR(again.v(16, 48).x, middle.v(16, 48).x, .001);
    AUREA_CHECK_NEAR(again.v(64, 48).x, middle.v(64, 48).x, .001);
}

AUREA_TEST(Gpu, AnimatedMaskPathMovesAndIsCached) {
    AUREA_REQUIRE_GPU();
    Scene s(128, 64);
    const LayerId id = white_full(s);
    Layer* l = s.comp->layer(id);
    Mask m = rect_mask(0, 10, 10, 40, 50);
    MaskPathKey a, b;
    a.frame = 0;
    a.points = m.points;
    b.frame = 10;
    b.points = rect_mask(0, 60, 10, 90, 50).points;
    m.pathKeys = {a, b};
    l->masks = {m};
    u32 h0 = 0, m0 = 0;
    gpu().renderer.mask_cache_stats(h0, m0);
    const FloatImage f0 = s.render(FrameIndex{0});
    const FloatImage f5 = s.render(FrameIndex{5});
    const FloatImage f5again = s.render(FrameIndex{5});
    const FloatImage f10 = s.render(FrameIndex{10});
    u32 h1 = 0, m1 = 0;
    gpu().renderer.mask_cache_stats(h1, m1);
    // No quadro 5 (linear): x 35..65.
    std::printf("    quadro 0: x20=%.2f x50=%.2f | quadro 5: x30=%.2f x50=%.2f x70=%.2f | quadro 10: x75=%.2f | cache +%u acertos +%u raster\n",
                f0.v(20, 30).x, f0.v(50, 30).x, f5.v(30, 30).x, f5.v(50, 30).x, f5.v(70, 30).x, f10.v(75, 30).x, h1 - h0, m1 - m0);
    AUREA_CHECK(f0.v(20, 30).x > 0.99f && f0.v(50, 30).x < 0.01f);
    AUREA_CHECK(f5.v(30, 30).x < 0.01f && f5.v(50, 30).x > 0.99f && f5.v(70, 30).x < 0.01f);
    AUREA_CHECK(f5.v(34, 30).x < 0.01f && f5.v(35, 30).x > 0.99f);   // borda exatamente em x = 35
    AUREA_CHECK(f10.v(75, 30).x > 0.99f && f10.v(20, 30).x < 0.01f);
    AUREA_CHECK_EQ(m1 - m0, 3u);   // três formas diferentes
    AUREA_CHECK(h1 - h0 >= 1u);    // o quadro 5 repetido reaproveita a cobertura
    (void)f5again;
}

AUREA_TEST(Gpu, TrackMatteAlphaAndLuma) {
    AUREA_REQUIRE_GPU();
    Scene s(128, 64);
    // Camada vermelha em tela cheia (embaixo) e a matte em cima (como no AE).
    const LayerId red = s.solid(128, 64, Vec4{1, 0, 0, 1}, 64, 32);
    const LayerId matte = s.solid(40, 20, Vec4{1, 1, 1, 1}, 64, 32);   // x 44..84, y 22..42
    Layer* r = s.comp->layer(red);
    r->matteSource = matte;
    r->matteMode = MatteMode::Alpha;
    const FloatImage alpha = s.render();
    r->matteMode = MatteMode::AlphaInverted;
    const FloatImage alphaInv = s.render();
    // Luma: matte cinza sRGB 0,25 cobrindo tudo → 25 % (e 75 % invertida).
    Layer* m = s.comp->layer(matte);
    m->shape.bounds = Rect{0, 0, 128, 64};
    m->shape.fillColor = Vec4{0.25f, 0.25f, 0.25f, 1};
    m->transform.anchor = Vec3{64, 32, 0};
    r->matteMode = MatteMode::Luma;
    const FloatImage luma = s.render();
    r->matteMode = MatteMode::LumaInverted;
    const FloatImage lumaInv = s.render();
    std::printf("    alfa: dentro %.3f fora %.3f (g %.3f) | invertido %.3f/%.3f | luma %.3f | luma invertida %.3f\n", alpha.v(64, 32).x,
                alpha.v(10, 10).x, alpha.v(64, 32).y, alphaInv.v(64, 32).x, alphaInv.v(10, 10).x, luma.v(10, 10).x, lumaInv.v(10, 10).x);
    // A matte não aparece por conta própria (o verde/azul do branco seria > 0).
    AUREA_CHECK(near4(alpha.v(64, 32), Vec4{1, 0, 0, 1}, 0.004f));
    AUREA_CHECK(near4(alpha.v(10, 10), Vec4{0, 0, 0, 1}, 0.004f));
    AUREA_CHECK(near4(alpha.v(43, 32), Vec4{0, 0, 0, 1}, 0.004f));
    AUREA_CHECK(near4(alphaInv.v(64, 32), Vec4{0, 0, 0, 1}, 0.004f));
    AUREA_CHECK(near4(alphaInv.v(10, 10), Vec4{1, 0, 0, 1}, 0.004f));
    AUREA_CHECK_NEAR(luma.v(10, 10).x, 0.25f, 0.01f);
    AUREA_CHECK_NEAR(lumaInv.v(10, 10).x, 0.75f, 0.01f);
    AUREA_CHECK(luma.v(10, 10).y < 0.004f);
}

AUREA_TEST(Gpu, ChromaKeyRemovesGreenAndKeepsSkin) {
    AUREA_REQUIRE_GPU();
    Scene s(128, 64);
    s.comp->set_transparent_background(true);
    // Esquerda: fundo verde com variação (luz desigual); direita: tons de pele.
    ImagePixels px = uniform_image(128, 64, 0, 0, 0);
    const u8 greens[4][3] = {{25, 184, 56}, {40, 170, 70}, {18, 200, 48}, {30, 150, 60}};
    const u8 skins[3][3] = {{222, 171, 140}, {141, 85, 60}, {250, 214, 190}};
    for (u32 y = 0; y < 64; ++y) {
        for (u32 x = 0; x < 128; ++x) {
            u8* p = &px.rgba[(static_cast<usize>(y) * 128 + x) * 4];
            const u8* c = x < 64 ? greens[(x / 16 + y / 16) % 4] : skins[((x - 64) / 22) % 3];
            p[0] = c[0]; p[1] = c[1]; p[2] = c[2];
        }
    }
    const LayerId id = s.image(std::move(px), 64, 32);
    s.add_effect(id, effect_keys::kChromaKey);   // cor-chave padrão: verde de fundo
    const FloatImage img = s.render();
    f32 greenMax = 0, skinMin = 1, skinShift = 0;
    for (u32 y = 2; y < 62; ++y) {
        for (u32 x = 2; x < 126; ++x) {
            if (x > 60 && x < 68) continue;   // fronteira (reamostragem)
            const Vec4 v = img.v(x, y);
            if (x < 64) {
                greenMax = std::max(greenMax, v.w);
            } else {
                skinMin = std::min(skinMin, v.w);
                const u8* c = skins[((x - 64) / 22) % 3];
                if ((x - 64) % 22 > 1 && (x - 64) % 22 < 20) skinShift = std::max(skinShift, std::fabs(srgb_encode(v.y) - c[1] / 255.0f));
            }
        }
    }
    // Chave de luma: tira os escuros.
    Scene s2(64, 32);
    s2.comp->set_transparent_background(true);
    ImagePixels bw = uniform_image(64, 32, 0, 0, 0);
    for (u32 y = 0; y < 32; ++y) for (u32 x = 32; x < 64; ++x) for (int c = 0; c < 3; ++c) bw.rgba[(static_cast<usize>(y) * 64 + x) * 4 + c] = 230;
    const LayerId lk = s2.image(std::move(bw), 32, 16);
    s2.add_effect(lk, effect_keys::kLumaKey);
    const FloatImage lum = s2.render();
    std::printf("    croma: alfa max no verde %.4f, alfa min na pele %.4f, desvio do verde da pele %.4f | luma: escuro %.3f claro %.3f\n",
                greenMax, skinMin, skinShift, lum.v(10, 16).w, lum.v(50, 16).w);
    AUREA_CHECK(greenMax < 0.02f);
    AUREA_CHECK(skinMin > 0.98f);
    AUREA_CHECK(skinShift < 0.02f);
    AUREA_CHECK(lum.v(10, 16).w < 0.01f && lum.v(50, 16).w > 0.99f);
}

AUREA_TEST(Gpu, OminoDiffusionPaletteAlphaIdentityAndDirection) {
    AUREA_REQUIRE_GPU();
    Scene s(64,64);
    s.comp->set_transparent_background(true);
    auto pixels = uniform_image(64,64,0,0,0,128);
    for (u32 y=0;y<64;++y) for (u32 x=0;x<64;++x) {
        auto* p = &pixels.rgba[(y*64+x)*4];
        p[0]=static_cast<u8>(x*4); p[1]=static_cast<u8>(y*4); p[2]=static_cast<u8>((x+y)*2);
        if (x<8) p[3]=0;
    }
    const auto id=s.image(std::move(pixels),32,32);
    const auto original=s.render();
    auto& fx=s.add_effect(id,"aurea.stylize.omino_diffusion");
    fx.params[0].constant.v[0]=0;
    const auto identity=s.render();
    for (usize i=0;i<original.px.size();++i) AUREA_CHECK_NEAR(original.px[i],identity.px[i],.001f);
    fx.params[0].constant.v[0]=100;
    const auto horizontal=s.render();
    fx.params[2].constant.v[0]=90;
    const auto vertical=s.render();
    f32 delta=0;
    for (u32 y=1;y<63;++y) for (u32 x=1;x<63;++x) {
        auto a=horizontal.v(x,y),b=vertical.v(x,y),o=original.v(x,y);
        AUREA_CHECK_NEAR(a.w,o.w,.002f);
        if (a.w>.01f) {
            for (float c : {a.x/a.w,a.y/a.w,a.z/a.w}) AUREA_CHECK(c<.005f || c>.995f);
        }
        delta+=std::abs(a.x-b.x)+std::abs(a.y-b.y);
    }
    AUREA_CHECK(delta>10);
    fx.params[1].constant.v[0]=10; fx.params[4].constant.v[0]=64;
    const auto extreme=s.render();
    for (float value:extreme.px) AUREA_CHECK(std::isfinite(value));
    const auto again=s.render(FrameIndex{45});
    for (usize i=0;i<extreme.px.size();++i) AUREA_CHECK_NEAR(extreme.px[i],again.px[i],.001f);
}

AUREA_TEST(Gpu, NativeBoxAndDirectionalBlurPreserveUniformAndSpreadImpulse) {
    AUREA_REQUIRE_GPU();
    for (const char* key : {effect_keys::kBoxBlur,effect_keys::kDirectionalBlur}) {
        Scene s(64,64);
        s.comp->set_transparent_background(true);
        auto pixels = uniform_image(64,64,0,0,0);
        for (usize i=0;i<pixels.rgba.size();i+=4) pixels.rgba[i+3]=0;
        const usize p=(32*64+32)*4;
        for (u32 c=0;c<4;++c) pixels.rgba[p+c]=255;
        auto id=s.image(std::move(pixels),32,32);
        auto& fx=s.add_effect(id,key);
        fx.params[0].constant.v[0]=4.f;
        const auto image=s.render();
        f32 energy=0.f;
        for (u32 y=0;y<64;++y) for (u32 x=0;x<64;++x) energy+=image.v(x,y).w;
        AUREA_CHECK(std::abs(energy-1.f)<.05f);
        AUREA_CHECK(image.v(29,32).w>.001f);
        if(key==effect_keys::kBoxBlur) AUREA_CHECK(image.v(32,29).w>.001f);
        else AUREA_CHECK(image.v(32,29).w<.001f);
        Scene flat(32,32);
        flat.comp->set_transparent_background(true);
        auto fid=flat.image(uniform_image(32,32,100,150,200),16,16);
        const auto before=flat.render();
        auto& ff=flat.add_effect(fid,key);
        ff.params[0].constant.v[0]=64.f;
        ff.params[2].constant.v[0]=1.f;
        const auto after=flat.render();
        AUREA_CHECK(std::abs(after.v(2,2).x-before.v(2,2).x)<.003f);
        AUREA_CHECK(after.v(2,2).w>.99f);
    }
}

AUREA_TEST(Gpu, NativeOpticalEffectsPreserveIdentityAndFinitePixels) {
    AUREA_REQUIRE_GPU();
    for (const char* key : {effect_keys::kLensFlare, effect_keys::kRipple, effect_keys::kOpticsCompensation}) {
        Scene s(64, 64);
        s.comp->set_transparent_background(true);
        const auto id = s.image(uniform_image(64, 64, 120, 80, 30), 32, 32);
        const auto original = s.render();
        auto& fx = s.add_effect(id, key);
        const auto active = s.render();
        for (u32 y=0; y<64; ++y) for (u32 x=0; x<64; ++x) {
            const auto v = active.v(x,y);
            AUREA_CHECK(std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z));
            AUREA_CHECK(v.w >= 0.f && v.w <= 1.001f);
        }
        if (key == effect_keys::kLensFlare) AUREA_CHECK(active.v(32,32).x > original.v(32,32).x + .1f);
        fx.params[2].constant.v[0] = 0.f;
        const auto neutral = s.render();
        AUREA_CHECK(std::abs(neutral.v(32,32).x - original.v(32,32).x) < .001f);
        AUREA_CHECK(std::abs(neutral.v(2,2).w - original.v(2,2).w) < .001f);
    }
}

AUREA_TEST(Gpu, NativeWipesHaveExactEndpointsAndDeterministicBlocks) {
    AUREA_REQUIRE_GPU();
    for (const char* key : {effect_keys::kLinearWipe, effect_keys::kRadialWipe, effect_keys::kBlockDissolve}) {
        Scene s(64, 64);
        s.comp->set_transparent_background(true);
        const auto id = s.image(uniform_image(64, 64, 220, 130, 40), 32, 32);
        auto& fx = s.add_effect(id, key);
        fx.params[0].constant.v[0] = 0.f;
        const auto full = s.render();
        AUREA_CHECK(full.v(16, 16).w > .99f);
        fx.params[0].constant.v[0] = 100.f;
        const auto empty = s.render();
        AUREA_CHECK(empty.v(16, 16).w < .001f && empty.v(48, 48).w < .001f);
        fx.params[0].constant.v[0] = 50.f;
        const auto first = s.render();
        const auto again = s.render();
        f32 alphaSum = 0.f;
        for (u32 y = 1; y < 63; ++y) for (u32 x = 1; x < 63; ++x) {
            const auto a = first.v(x, y), b = again.v(x, y);
            AUREA_CHECK(std::abs(a.w - b.w) < .001f);
            AUREA_CHECK(std::isfinite(a.x) && a.x <= a.w + .001f);
            alphaSum += a.w;
        }
        AUREA_CHECK(alphaSum > 20.f && alphaSum < 3820.f);
        fx.params[3].constant.v[0] = 1.f;
        const auto reverse = s.render();
        for (u32 y = 2; y < 62; y += 5) for (u32 x = 2; x < 62; x += 5)
            AUREA_CHECK(std::abs(first.v(x,y).w + reverse.v(x,y).w - 1.f) < .02f);
    }
}

// =============================================================================
// Pacote de paridade — os efeitos novos na GPU real.
// =============================================================================
namespace {

const char* const kEffectPackGpuKeys[] = {
    effect_keys::kOscillate, effect_keys::kSwing, effect_keys::kWiggle,
    effect_keys::kIrisWipe, effect_keys::kBoxWipe, effect_keys::kVenetianBlinds,
    effect_keys::kRadialBlur, effect_keys::kMirror, effect_keys::kCrop, effect_keys::kVignette,
    effect_keys::kMosaic, effect_keys::kFindEdges, effect_keys::kHueSaturation,
    // Geradores e recorte do editor antigo — e os dois efeitos que ganharam
    // parâmetros no fim (pré-desfoque da chave; curvatura e escala da íris).
    effect_keys::kFractalNoise, effect_keys::kGradientRamp, effect_keys::kFourColorGradient,
    effect_keys::kAudioSpectrum, effect_keys::kStrokeOutline, effect_keys::kMatteRefine,
    effect_keys::kChromaKey, effect_keys::kLensBlur,
    // O VHS de Estilizar.
    effect_keys::kVhsLook,
};

f32 max_abs_diff(const FloatImage& a, const FloatImage& b) {
    f32 d = 0.0f;
    for (usize i = 0; i < a.px.size() && i < b.px.size(); ++i) d = std::max(d, std::fabs(a.px[i] - b.px[i]));
    return d;
}

bool all_finite(const FloatImage& img) {
    for (const f32 v : img.px) if (!std::isfinite(v)) return false;
    return true;
}

/// Degradê só em x (cada coluna uma cor): mover na vertical não muda nada.
ImagePixels column_gradient(u32 w, u32 h) {
    ImagePixels px = uniform_image(w, h, 0, 0, 0);
    for (u32 y = 0; y < h; ++y) for (u32 x = 0; x < w; ++x) {
        u8* p = &px.rgba[(static_cast<usize>(y) * w + x) * 4];
        p[0] = static_cast<u8>(20 + x * 200 / std::max(1u, w - 1));
        p[1] = static_cast<u8>(230 - x * 200 / std::max(1u, w - 1));
        p[2] = 90;
    }
    return px;
}

} // namespace

AUREA_TEST(EffectPackGpu, NewEffectsRenderFinitePixelsAtDefaultsDemoAndTypedExtremes) {
    AUREA_REQUIRE_GPU();
    for (const char* key : kEffectPackGpuKeys) {
        Scene s(64, 64);
        const LayerId id = s.image(reference_image(48, 48), 32, 32);
        EffectInstance& fx = s.add_effect(id, key);
        AUREA_CHECK_MSG(all_finite(s.render(FrameIndex{5})), key);
        const Effect* effect = gpu().effects.find(fx.type);
        const ParameterRegistry* params = gpu().effects.params(fx.type);
        AUREA_CHECK_MSG(effect && params, key);
        if (!effect || !params) continue;
        std::vector<ParamValue> v(fx.params.size());
        for (usize i = 0; i < v.size(); ++i) v[i] = fx.params[i].constant;
        if (effect->demo_values(fx, v)) for (usize i = 0; i < v.size(); ++i) fx.params[i].constant = v[i];
        AUREA_CHECK_MSG(all_finite(s.render(FrameIndex{5})), key);
        for (u32 p = 0; p < params->count(); ++p) {
            const ParamSpec& spec = params->at(p);
            if (spec.type != ParamType::Float && spec.type != ParamType::Int) continue;
            for (const f32 end : {spec.typed_min(), spec.typed_max(), spec.minValue, spec.maxValue}) {
                Layer* l = s.comp->layer(id);
                const ParamValue keep = l->effects[0].params[p].constant;
                l->effects[0].params[p].constant = ParamValue::scalar(end);
                const bool ok = all_finite(s.render(FrameIndex{11}));
                if (!ok) std::printf("\n    %s: parametro %u em %g deu pixel nao-finito", key, p, end);
                AUREA_CHECK(ok);
                l->effects[0].params[p].constant = keep;
            }
        }
    }
}

AUREA_TEST(EffectPackGpu, ShapeWipesHaveExactEndpointsAndReverseIsTheComplement) {
    AUREA_REQUIRE_GPU();
    for (const char* key : {effect_keys::kIrisWipe, effect_keys::kBoxWipe, effect_keys::kVenetianBlinds}) {
        Scene s(64, 64);
        s.comp->set_transparent_background(true);
        const auto id = s.image(uniform_image(64, 64, 220, 130, 40), 32, 32);
        auto& fx = s.add_effect(id, key);
        fx.params[1].constant.v[0] = 30.0f;   // a suavidade não pode mexer nas pontas
        fx.params[0].constant.v[0] = 0.0f;
        const auto full = s.render();
        AUREA_CHECK_MSG(full.v(2, 2).w > .99f && full.v(32, 32).w > .99f && full.v(61, 61).w > .99f, key);
        fx.params[0].constant.v[0] = 100.0f;
        const auto empty = s.render();
        AUREA_CHECK_MSG(empty.v(32, 32).w < .001f && empty.v(2, 60).w < .001f, key);
        fx.params[1].constant.v[0] = 0.0f;
        fx.params[0].constant.v[0] = 50.0f;
        const auto half = s.render();
        f32 alpha = 0.0f;
        for (u32 y = 0; y < 64; ++y) for (u32 x = 0; x < 64; ++x) {
            const Vec4 v = half.v(x, y);
            AUREA_CHECK(std::isfinite(v.x) && v.x <= v.w + .001f);
            alpha += v.w;
        }
        AUREA_CHECK_MSG(alpha > 200.0f && alpha < 3900.0f, key);
        fx.params[2].constant = ParamValue::boolean(true);
        const auto reverse = s.render();
        for (u32 y = 2; y < 62; y += 5) for (u32 x = 2; x < 62; x += 5)
            AUREA_CHECK(std::abs(half.v(x, y).w + reverse.v(x, y).w - 1.f) < .02f);
    }
    // Íris: o centro some por último; a caixa com 50% ainda cobre o centro.
    Scene s(64, 64);
    s.comp->set_transparent_background(true);
    const auto id = s.image(uniform_image(64, 64, 200, 200, 200), 32, 32);
    auto& iris = s.add_effect(id, effect_keys::kIrisWipe);
    iris.params[0].constant.v[0] = 60.0f;
    const auto img = s.render();
    AUREA_CHECK(img.v(32, 32).w > .99f);
    AUREA_CHECK(img.v(1, 1).w < .01f);
}

AUREA_TEST(EffectPackGpu, OscillateCyclesMovesPixelsAndMatchesFinalRender) {
    AUREA_REQUIRE_GPU();
    Scene s(64,64);
    const auto id=s.image(uniform_image(16,16,255,255,255),32,32);
    auto& fx=s.add_effect(id,effect_keys::kOscillateCycles);
    fx.params[1].constant=ParamValue::scalar(0);
    fx.params[2].constant=ParamValue::scalar(1);
    fx.params[3].constant=ParamValue::scalar(12);
    fx.params[5].constant=ParamValue::scalar(.25f);
    const auto right=s.render(FrameIndex{0});
    AUREA_CHECK(right.v(26,32).x<.01f);
    AUREA_CHECK(right.v(44,32).x>.9f);
    const auto left=s.render(FrameIndex{15});
    AUREA_CHECK(left.v(20,32).x>.9f);
    AUREA_CHECK(left.v(38,32).x<.01f);
    AUREA_CHECK(max_abs_diff(left,s.render(FrameIndex{15},1,true))<.001f);
    AUREA_CHECK(max_abs_diff(right,s.render(FrameIndex{0}))<.001f);
}

AUREA_TEST(EffectPackGpu, AuroraLightsTheSkyReflectsInTheWaterAndAnimates) {
    // Aurora (Gerar, 0.2.7): céu com cortinas na cor principal acima do
    // horizonte, o reflexo mais fraco embaixo, e o relógio anda.
    AUREA_REQUIRE_GPU();
    Scene s(160, 90);
    const auto id = s.image(uniform_image(160, 90, 0, 0, 0), 80, 45);
    const auto black = s.render();
    auto& fx = s.add_effect(id, effect_keys::kAurora);
    fx.params[1].constant = ParamValue::scalar(160.0f);   // quantidade
    const auto a = s.render(FrameIndex{0});
    auto band = [](const FloatImage& img, u32 y0, u32 y1) {
        Vec4 sum{0, 0, 0, 0}; u32 n = 0;
        for (u32 y = y0; y < y1; ++y) for (u32 x = 0; x < 160; x += 2) { const Vec4 v = img.v(x, y); sum.x += v.x; sum.y += v.y; sum.z += v.z; ++n; }
        return Vec4{sum.x / n, sum.y / n, sum.z / n, 0};
    };
    const Vec4 sky = band(a, 8, 38), water = band(a, 55, 85);
    std::printf("\n    aurora: ceu %.4f %.4f %.4f  agua %.4f %.4f %.4f\n", sky.x, sky.y, sky.z, water.x, water.y, water.z);
    AUREA_CHECK(sky.y > 0.01f);                 // a aurora acende o céu
    AUREA_CHECK(sky.y > sky.x * 1.5f);          // verde-ciano, não branco
    AUREA_CHECK(water.y > 0.0005f && water.y < sky.y);   // reflexo, mais fraco
    const auto later = s.render(FrameIndex{90});
    AUREA_CHECK(max_abs_diff(a, later) > 0.005f);        // anima
    AUREA_CHECK(max_abs_diff(a, s.render(FrameIndex{0})) < 1e-5f);   // determinístico
    fx.params[21].constant = ParamValue::scalar(0.0f);   // opacidade
    AUREA_CHECK(max_abs_diff(black, s.render(FrameIndex{0})) < 1e-5f);
}

AUREA_TEST(EffectPackGpu, AuroraReferenceSettingsPreview) {
    // Os valores da tela de referência (0.2.7): Distorção −24, Quantidade 140,
    // Escala 7,3, Comprimento 64, Exposição 39, Detalhe 94, Curvatura 6,9,
    // Brilho do céu 25,3, Deslocamento −332, Velocidade 46. Salva a imagem
    // para conferir a olho (aurora_referencia.png na pasta do teste).
    AUREA_REQUIRE_GPU();
    Scene s(640, 360);
    const auto id = s.image(uniform_image(640, 360, 0, 0, 0), 320, 180);
    auto& fx = s.add_effect(id, effect_keys::kAurora);
    const f32 values[] = {-24.f, 140.f, 7.3f, 64.f, 39.f, 94.f, 6.9f, 25.3f};
    for (u32 i = 0; i < 8; ++i) fx.params[i].constant = ParamValue::scalar(values[i]);
    fx.params[11].constant = ParamValue::scalar(-332.f);
    fx.params[12].constant = ParamValue::scalar(46.f);
    const auto img = s.render(FrameIndex{22});
    (void)write_png("aurora_referencia.png", img.encoded());
    AUREA_CHECK(img.mean().y > 0.005f);
}

AUREA_TEST(EffectPackGpu, AuroraFollowsTheCompositionCameraLikeA3DSky) {
    // 0.3.0: a Aurora é um efeito 3D — com câmera na composição, o céu gira
    // com ela (a aurora fica no lugar dela no mundo). "Seguir a câmera 3D"
    // desligado = o céu da câmera virtual de sempre.
    AUREA_REQUIRE_GPU();
    Scene s(160, 90);
    const auto id = s.image(uniform_image(160, 90, 0, 0, 0), 80, 45);
    auto& fx = s.add_effect(id, effect_keys::kAurora);
    fx.params[1].constant = ParamValue::scalar(160.0f);
    const auto plain = s.render(FrameIndex{10});
    const LayerId cam = s.comp->add_layer(LayerKind::Camera, "camera");
    Layer* c = s.comp->layer(cam);
    c->start = FrameIndex{0};
    c->end = s.comp->duration();
    c->transform.anchor = Vec3{0, 0, 0};
    c->transform.position = Vec3{80, 45, -108};
    c->camera.fov = 50.0f;
    c->camera.active = true;
    const auto straight = s.render(FrameIndex{10});
    c->transform.rotation = Vec3{0, 35, 0};
    const auto turned = s.render(FrameIndex{10});
    AUREA_CHECK_MSG(max_abs_diff(straight, turned) > 0.005f, "girar a câmera devia girar o céu");
    AUREA_CHECK(turned.mean().y > 0.002f);
    fx.params[22].constant = ParamValue::boolean(false);   // não seguir
    AUREA_CHECK_MSG(max_abs_diff(plain, s.render(FrameIndex{10})) < 1e-4f, "sem seguir, a câmera não mexe na aurora");
}

AUREA_TEST(EffectPackGpu, AuroraQualityLevelsAgreeAndReportFullHdCost) {
    // A cúpula muda só a densidade e o número de lâminas: as três qualidades
    // dão o mesmo céu (média), e o custo em 1080p fica impresso.
    AUREA_REQUIRE_GPU();
    Scene s(1920, 1080);
    const auto id = s.image(uniform_image(1920, 1080, 0, 0, 0), 960, 540);
    auto& fx = s.add_effect(id, effect_keys::kAurora);
    fx.params[1].constant = ParamValue::scalar(140.0f);
    Vec4 means[3];
    for (u32 q = 0; q < 3; ++q) {
        fx.params[23].constant = ParamValue::scalar(static_cast<f32>(q));
        means[q] = s.render(FrameIndex{30}).mean();   // aquece o pipeline
        // Tempo de GPU dos efeitos (consultas de tempo), o melhor de 8 quadros.
        Gpu& g = gpu();
        RenderSettings rs;
        rs.gpuTimers = true;
        rs.finalQuality = true;
        OffscreenTarget off{g.target(1920, 1080), 1920, 1080};
        f32 best = 1e9f;
        static u64 frame = 910000;
        for (int r = 0; r < 8; ++r) {
            FrameSnapshot snap;
            FrameStats stats;
            RenderTimings timings;
            g.renderer.prepare(*s.comp, s.project, FrameIndex{31 + r}, &s.media, &Scene::lookup, &s, rs, ++frame, 0,
                               DecodeMode::Still, 1.0f, snap);
            AUREA_CHECK(g.renderer.render(snap, rs, &off, stats, timings).ok());
            g.backend.wait_idle();
            if (timings.gpuMeasured && timings.gpuEffectsMs > 0.0f) best = std::min(best, timings.gpuEffectsMs);
        }
        std::printf("\n    aurora 1080p qualidade %u: GPU dos efeitos %.2f ms, media verde %.4f", q, best, means[q].y);
    }
    std::printf("\n");
    AUREA_CHECK(means[1].y > 0.003f);
    AUREA_CHECK(std::fabs(means[0].y - means[2].y) < 0.35f * means[2].y);
    AUREA_CHECK(std::fabs(means[1].y - means[2].y) < 0.25f * means[2].y);
}

AUREA_TEST(EffectPackGpu, OscillatorDepthDoesNotClipTwoDAndThreeDStillProjectsDepth) {
    AUREA_REQUIRE_GPU();
    Scene s(96, 96);
    const auto id = s.image(uniform_image(16, 16, 255, 255, 255), 48, 48);
    const auto original = s.render();
    auto& fx = s.add_effect(id, effect_keys::kOscillateCycles);
    fx.params[1].constant = ParamValue::scalar(0);
    fx.params[2].constant = ParamValue::scalar(0);
    fx.params[3].constant = ParamValue::scalar(12);
    for (u32 mode : {1u, 2u}) {
        fx.params[0].constant = ParamValue::scalar(static_cast<f32>(mode));
        for (f32 phase : {0.f, .5f}) {
            // Depth's extrema are a quarter cycle after Orbit's extrema.
            fx.params[5].constant = ParamValue::scalar(phase + (mode == 1 ? .25f : 0.f));
            // 0.2.7: no 2D a profundidade é perspectiva (escala), não Z — a
            // camada nunca some pelo corte de profundidade da GPU.
            const auto frame = s.render();
            AUREA_CHECK(original.v(48, 48).x > .9f && frame.v(48, 48).x > .9f);
        }
    }
    s.comp->layer(id)->threeD = true;
    fx.params[0].constant = ParamValue::scalar(2);
    fx.params[5].constant = ParamValue::scalar(0);
    const auto far = s.render();
    fx.params[5].constant = ParamValue::scalar(.5f);
    const auto near = s.render();
    AUREA_CHECK(far.v(48, 48).x > .9f && near.v(48, 48).x > .9f);
    AUREA_CHECK(near.mean().x > far.mean().x * 1.1f);
}

AUREA_TEST(MotionBlurGpu, OscillatorExposureResolvesPhaseAtEverySample) {
    AUREA_REQUIRE_GPU();
    Scene s(128, 96);
    const auto id = s.image(uniform_image(8, 16, 255, 255, 255), 64, 48);
    auto& fx = s.add_effect(id, effect_keys::kOscillateCycles);
    fx.params[1].constant = ParamValue::scalar(0);
    fx.params[2].constant = ParamValue::scalar(4);
    fx.params[3].constant = ParamValue::scalar(24);
    const auto sharp = s.render();
    s.comp->layer(id)->motionBlur = true;
    auto& mb = s.comp->motion_blur();
    mb.enabled = true; mb.shutterAngle = 360; mb.shutterPhase = -180;
    const auto blurred = s.render(FrameIndex{0}, 1, true);
    // The shutter spans negative time (held) through a positive moving phase.
    AUREA_CHECK(blurred.v(72, 48).x > .05f && sharp.v(72, 48).x < .01f);
    AUREA_CHECK(max_abs_diff(blurred, sharp) > .1f);
    AUREA_CHECK_NEAR(blurred.mean().x, sharp.mean().x, sharp.mean().x * .06f);
}

AUREA_TEST(EffectPackGpu, OscillateMovesTheLayerAndSettlesBackExactly) {
    AUREA_REQUIRE_GPU();
    Scene s(64, 64);
    const auto id = s.image(uniform_image(16, 16, 255, 255, 255), 32, 32);
    const FloatImage plain = s.render();
    auto& fx = s.add_effect(id, effect_keys::kOscillate);
    fx.params[1].constant = ParamValue::scalar(12.0f);   // 12 px para a direita
    fx.params[3].constant = ParamValue::scalar(90.0f);   // pico no quadro 0
    const FloatImage moved = s.render();
    AUREA_CHECK(moved.v(26, 32).x < .01f);       // a borda esquerda saiu dali
    AUREA_CHECK(moved.v(44, 32).x > .9f);        // e chegou 12 px depois
    fx.params[8].constant = ParamValue::scalar(4.0f);    // decaimento 4/s
    AUREA_CHECK(max_abs_diff(s.render(FrameIndex{150}), plain) < 1e-3f);
}

AUREA_TEST(EffectPackGpu, ShakeDirectionConstrainsTheAxisAndDecayStopsIt) {
    AUREA_REQUIRE_GPU();
    Scene s(64, 64);
    const auto id = s.image(column_gradient(64, 64), 32, 32);
    const FloatImage plain = s.render(FrameIndex{7});
    auto& fx = s.add_effect(id, effect_keys::kShake);
    fx.params[1].constant = ParamValue::scalar(0.0f);    // só a amplitude "horizontal"
    fx.params[0].constant = ParamValue::scalar(10.0f);
    const FloatImage sideways = s.render(FrameIndex{7});
    AUREA_CHECK(max_abs_diff(sideways, plain) > .02f);
    // Direção 90°: o tremor vira vertical — num degradê só em x, nada muda.
    fx.params[15].constant = ParamValue::scalar(90.0f);
    AUREA_CHECK(max_abs_diff(s.render(FrameIndex{7}), plain) < .004f);
    fx.params[15].constant = ParamValue::scalar(0.0f);
    fx.params[16].constant = ParamValue::scalar(6.0f);   // decaimento
    AUREA_CHECK(max_abs_diff(s.render(FrameIndex{7}), plain) > .002f);
    AUREA_CHECK(max_abs_diff(s.render(FrameIndex{200}), plain) < 1e-3f);
}

AUREA_TEST(DropShadowGpu, OpaqueClipEdgesDoNotCoverTheExpandedShadow) {
    AUREA_REQUIRE_GPU();
    Scene s(96, 80);
    s.comp->set_transparent_background(true);
    SyntheticConfig video; video.width = 24; video.height = 24;
    const LayerId id = s.video(video, 32, 40);
    auto& fx = s.add_effect(id, effect_keys::kDropShadow);
    fx.params[1].constant = ParamValue::scalar(100);
    fx.params[2].constant = ParamValue::scalar(0);
    fx.params[3].constant = ParamValue::scalar(24);
    fx.params[4].constant = ParamValue::scalar(0);
    const auto frame = s.render();
    AUREA_CHECK(frame.v(36, 44).x > .9f && frame.v(36, 44).w > .99f);
    // The original clip ends at x=44. Its white right edge must not repeat
    // into x=56 and hide the black silhouette shifted 24 pixels to the right.
    AUREA_CHECK(near4(frame.v(56, 44), Vec4{0, 0, 0, 1}, .01f));
    AUREA_CHECK(frame.v(18, 40).w < .001f);
    AUREA_CHECK(frame.v(56, 20).w < .001f);
}

AUREA_TEST(DropShadowGpu, MaskedVideoUsesTheCutoutAndShadowOnlyRemovesTheClip) {
    AUREA_REQUIRE_GPU();
    Scene s(112, 80);
    s.comp->set_transparent_background(true);
    SyntheticConfig video; video.width = 64; video.height = 48;
    const LayerId id = s.video(video, 48, 40);
    s.comp->layer(id)->masks.push_back(rect_mask(1, 8, 8, 24, 40));
    auto& fx = s.add_effect(id, effect_keys::kDropShadow);
    fx.params[1].constant = ParamValue::scalar(100);
    fx.params[2].constant = ParamValue::scalar(0);
    fx.params[3].constant = ParamValue::scalar(32);
    fx.params[4].constant = ParamValue::scalar(0);
    const auto combined = s.render();
    AUREA_CHECK(combined.v(32, 44).w > .99f);
    AUREA_CHECK(near4(combined.v(64, 44), Vec4{0, 0, 0, 1}, .01f));
    AUREA_CHECK(combined.v(88, 44).w < .001f); // no shadow from the removed clip rectangle
    fx.params[5].constant = ParamValue::scalar(1);
    const auto isolated = s.render();
    AUREA_CHECK(isolated.v(32, 44).w < .001f);
    AUREA_CHECK(near4(isolated.v(64, 44), combined.v(64, 44), .001f));
    AUREA_CHECK(isolated.v(88, 44).w < .001f);
}

AUREA_TEST(DropShadowGpu, ShadowOnlyPreservesAlphaHolesColorAndZeroOpacity) {
    AUREA_REQUIRE_GPU();
    Scene s(112, 80);
    s.comp->set_transparent_background(true);
    auto source = uniform_image(48, 48, 255, 0, 0, 0);
    for (u32 y = 8; y < 40; ++y) for (u32 x = 8; x < 24; ++x) {
        if (x >= 12 && x < 16 && y >= 20 && y < 24) continue;
        source.rgba[(static_cast<usize>(y) * 48 + x) * 4 + 3] = 128;
    }
    const LayerId id = s.image(std::move(source), 48, 40);
    auto& fx = s.add_effect(id, effect_keys::kDropShadow);
    fx.params[0].constant = ParamValue::color(0, .5f, 1, .5f);
    fx.params[1].constant = ParamValue::scalar(80);
    fx.params[2].constant = ParamValue::scalar(0);
    fx.params[3].constant = ParamValue::scalar(32);
    fx.params[4].constant = ParamValue::scalar(0);
    fx.params[5].constant = ParamValue::scalar(1);
    const f32 alpha = (128.0f / 255.0f) * .8f * .5f;
    const auto isolated = s.render();
    AUREA_CHECK(near4(isolated.v(72, 32), Vec4{0, .5f * alpha, alpha, alpha}, .004f));
    AUREA_CHECK(isolated.v(70, 38).w < .001f); // the cutout hole remains a hole
    AUREA_CHECK(isolated.v(40, 32).w < .001f); // original red foreground removed
    fx.params[4].constant = ParamValue::scalar(8);
    const auto soft = s.render();
    AUREA_CHECK(soft.v(62, 32).w > .001f && soft.v(62, 32).w < alpha * .5f);
    AUREA_CHECK(soft.v(52, 32).w < .001f);
    fx.params[4].constant = ParamValue::scalar(0);
    fx.params[3].constant = ParamValue::scalar(0);
    AUREA_CHECK(near4(s.render().v(40, 32), Vec4{0, .5f * alpha, alpha, alpha}, .004f));
    fx.params[1].constant = ParamValue::scalar(0);
    for (const f32 value : s.render().px) AUREA_CHECK(std::fabs(value) < .001f);
    fx.params[1].constant = ParamValue::scalar(100);
    fx.params[0].constant = ParamValue::color(0, .5f, 1, 0);
    for (const f32 value : s.render().px) AUREA_CHECK(std::fabs(value) < .001f);
}

AUREA_TEST(EffectPackGpu, FinishingEffectsAreNeutralAtZeroAndDoWhatTheySay) {
    AUREA_REQUIRE_GPU();
    // Cortar bordas: 50% à esquerda some com a metade esquerda.
    {
        Scene s(64, 64);
        s.comp->set_transparent_background(true);
        const auto id = s.image(uniform_image(64, 64, 200, 100, 50), 32, 32);
        const FloatImage plain = s.render();
        auto& fx = s.add_effect(id, effect_keys::kCrop);
        AUREA_CHECK(max_abs_diff(s.render(), plain) < 1e-4f);
        fx.params[0].constant = ParamValue::scalar(50.0f);
        const FloatImage cut = s.render();
        AUREA_CHECK(cut.v(10, 30).w < .001f && cut.v(40, 30).w > .99f);
    }
    // Vinheta: o centro fica, os cantos escurecem; intensidade 0 é neutra.
    {
        Scene s(64, 64);
        const auto id = s.image(uniform_image(64, 64, 200, 200, 200), 32, 32);
        const FloatImage plain = s.render();
        auto& fx = s.add_effect(id, effect_keys::kVignette);
        fx.params[0].constant = ParamValue::scalar(100.0f);
        fx.params[1].constant = ParamValue::scalar(20.0f);
        const FloatImage dark = s.render();
        AUREA_CHECK(std::fabs(dark.v(32, 32).x - plain.v(32, 32).x) < 1e-3f);
        AUREA_CHECK(dark.v(1, 1).x < plain.v(1, 1).x * 0.5f);
        fx.params[0].constant = ParamValue::scalar(0.0f);
        AUREA_CHECK(max_abs_diff(s.render(), plain) < 1e-4f);
    }
    // Mosaico: dentro de uma célula, uma cor só.
    {
        Scene s(64, 64);
        const auto id = s.image(column_gradient(64, 64), 32, 32);
        auto& fx = s.add_effect(id, effect_keys::kMosaic);
        fx.params[0].constant = ParamValue::scalar(16.0f);
        const FloatImage img = s.render();
        AUREA_CHECK(std::fabs(img.v(17, 20).x - img.v(30, 27).x) < 1e-3f);
        AUREA_CHECK(std::fabs(img.v(17, 20).x - img.v(34, 20).x) > 1e-2f);
    }
    // Detectar bordas: numa cor lisa não há borda; invertido = branco.
    {
        Scene s(64, 64);
        const auto id = s.image(uniform_image(64, 64, 40, 160, 90), 32, 32);
        const FloatImage plain = s.render();
        auto& fx = s.add_effect(id, effect_keys::kFindEdges);
        const FloatImage edges = s.render();
        AUREA_CHECK(edges.v(32, 32).x > .98f && edges.v(32, 32).y > .98f);
        fx.params[3].constant = ParamValue::scalar(0.0f);
        AUREA_CHECK(max_abs_diff(s.render(), plain) < 1e-4f);
    }
    // Matiz e saturação: 180° leva o vermelho ao ciano; -100% tira a cor.
    {
        Scene s(64, 64);
        const auto id = s.image(uniform_image(64, 64, 230, 20, 20), 32, 32);
        const FloatImage plain = s.render();
        auto& fx = s.add_effect(id, effect_keys::kHueSaturation);
        AUREA_CHECK(max_abs_diff(s.render(), plain) < 1e-4f);
        fx.params[0].constant = ParamValue::scalar(180.0f);
        const Vec4 cyan = s.render().v(32, 32);
        AUREA_CHECK(cyan.x < .05f && cyan.y > .5f && cyan.z > .5f);
        fx.params[0].constant = ParamValue::scalar(0.0f);
        fx.params[1].constant = ParamValue::scalar(-100.0f);
        const Vec4 gray = s.render().v(32, 32);
        AUREA_CHECK(std::fabs(gray.x - gray.y) < 2e-3f && std::fabs(gray.y - gray.z) < 2e-3f);
    }
    // Espelho: a metade direita é o reflexo exato da esquerda.
    {
        Scene s(64, 64);
        const auto id = s.image(column_gradient(64, 64), 32, 32);
        s.add_effect(id, effect_keys::kMirror);
        const FloatImage img = s.render();
        for (u32 x = 0; x < 32; x += 3) AUREA_CHECK(std::fabs(img.v(x, 20).x - img.v(63 - x, 20).x) < 2e-3f);
    }
    // Desfoque radial: zoom preserva o centro, amplitude 0 é neutra.
    {
        Scene s(64, 64);
        const auto id = s.image(reference_image(64, 64), 32, 32);
        const FloatImage plain = s.render();
        auto& fx = s.add_effect(id, effect_keys::kRadialBlur);
        fx.params[0].constant = ParamValue::scalar(1.0f);
        fx.params[1].constant = ParamValue::scalar(60.0f);
        const FloatImage zoom = s.render();
        AUREA_CHECK(max_abs_diff(zoom, plain) > .01f);
        AUREA_CHECK(near4(zoom.v(32, 32), plain.v(32, 32), .03f));
        fx.params[1].constant = ParamValue::scalar(0.0f);
        AUREA_CHECK(max_abs_diff(s.render(), plain) < 1e-4f);
    }
}

AUREA_TEST(EffectPackGpu, FractalNoiseIsDeterministicPerSeedAndEvolves) {
    AUREA_REQUIRE_GPU();
    Scene s(64, 64);
    const auto id = s.image(uniform_image(64, 64, 255, 255, 255), 32, 32);
    auto& fx = s.add_effect(id, effect_keys::kFractalNoise);
    fx.params[2].constant = ParamValue::scalar(200.0f);   // contraste
    fx.params[6].constant = ParamValue::scalar(16.0f);    // célula de 16 px: várias no quadro
    const FloatImage a = s.render(FrameIndex{3});
    AUREA_CHECK(all_finite(a));
    // Mesma semente, mesmo quadro: os mesmos bits — e é ruído, não cinza liso.
    AUREA_CHECK(max_abs_diff(s.render(FrameIndex{3}), a) < 1e-5f);
    f32 lo = 1.0f, hi = 0.0f;
    for (u32 y = 2; y < 62; y += 3) for (u32 x = 2; x < 62; x += 3) {
        lo = std::min(lo, a.v(x, y).x);
        hi = std::max(hi, a.v(x, y).x);
        AUREA_CHECK(std::fabs(a.v(x, y).x - a.v(x, y).y) < 1e-3f);   // cinza
    }
    AUREA_CHECK(hi - lo > 0.2f);
    // Outra semente: outro campo. A evolução muda o campo sem pular.
    fx.params[11].constant = ParamValue::scalar(2.0f);
    const FloatImage other = s.render(FrameIndex{3});
    AUREA_CHECK(max_abs_diff(other, a) > 0.1f);
    fx.params[11].constant = ParamValue::scalar(1.0f);
    fx.params[8].constant = ParamValue::scalar(180.0f);
    const FloatImage evolved = s.render(FrameIndex{3});
    AUREA_CHECK(max_abs_diff(evolved, a) > 0.02f);
    fx.params[8].constant = ParamValue::scalar(0.0f);
    AUREA_CHECK(max_abs_diff(s.render(FrameIndex{3}), a) < 1e-5f);
    // Cada tipo de ruído e de fractal desenha algo finito e diferente de liso.
    for (u32 noise = 0; noise < 5; ++noise) for (u32 fractal = 0; fractal < 3; ++fractal) {
        fx.params[0].constant = ParamValue::scalar(static_cast<f32>(noise));
        fx.params[1].constant = ParamValue::scalar(static_cast<f32>(fractal));
        const FloatImage img = s.render(FrameIndex{3});
        AUREA_CHECK(all_finite(img));
        f32 l = 1.0f, h = 0.0f;
        for (u32 y = 2; y < 62; y += 5) for (u32 x = 2; x < 62; x += 5) {
            l = std::min(l, img.v(x, y).x);
            h = std::max(h, img.v(x, y).x);
        }
        AUREA_CHECK_MSG(h - l > 0.05f, "ruido liso demais");
    }
    // Opacidade 0 é neutra.
    fx.params[13].constant = ParamValue::scalar(0.0f);
    const FloatImage plain = s.render(FrameIndex{3});
    AUREA_CHECK(plain.v(32, 32).x > .99f);
}

AUREA_TEST(EffectPackGpu, GradientRampHasItsTwoColorsAtTheEndpoints) {
    AUREA_REQUIRE_GPU();
    Scene s(64, 64);
    const auto id = s.image(uniform_image(64, 64, 128, 128, 128), 32, 32);
    const FloatImage plain = s.render();
    auto& fx = s.add_effect(id, effect_keys::kGradientRamp);
    // Do preto (topo) ao branco (base), linear.
    const FloatImage ramp = s.render();
    AUREA_CHECK(all_finite(ramp));
    AUREA_CHECK(ramp.v(32, 1).x < 0.2f && ramp.v(32, 62).x > 0.9f);
    AUREA_CHECK(ramp.v(32, 20).x < ramp.v(32, 44).x);
    AUREA_CHECK(std::fabs(ramp.v(5, 32).x - ramp.v(58, 32).x) < 1e-3f);   // só depende de y
    AUREA_CHECK(ramp.v(32, 32).w > .99f);                                  // o alfa da camada fica
    // Cores trocadas: o degradê inverte.
    fx.params[3].constant = ParamValue::color(1.0f, 1.0f, 1.0f, 1.0f);
    fx.params[4].constant = ParamValue::color(0.0f, 0.0f, 0.0f, 1.0f);
    const FloatImage flipped = s.render();
    AUREA_CHECK(flipped.v(32, 1).x > 0.9f && flipped.v(32, 62).x < 0.2f);
    // Radial: o ponto inicial no centro tem a cor inicial, o canto a final.
    fx.params[0].constant = ParamValue::scalar(1.0f);
    fx.params[1].constant = ParamValue::vec2(0.5f, 0.5f);
    fx.params[2].constant = ParamValue::vec2(1.0f, 0.5f);
    const FloatImage radial = s.render();
    AUREA_CHECK(radial.v(32, 32).x > 0.9f && radial.v(1, 1).x < 0.2f);
    AUREA_CHECK(std::fabs(radial.v(32, 8).x - radial.v(8, 32).x) < 2e-2f);   // círculo
    // 100% do original é neutro; a dispersão mantém tudo finito.
    fx.params[6].constant = ParamValue::scalar(100.0f);
    AUREA_CHECK(max_abs_diff(s.render(), plain) < 1e-4f);
    fx.params[6].constant = ParamValue::scalar(0.0f);
    fx.params[5].constant = ParamValue::scalar(40.0f);
    AUREA_CHECK(all_finite(s.render()));
}

AUREA_TEST(EffectPackGpu, FourColorGradientPutsEachColorAtItsCorner) {
    AUREA_REQUIRE_GPU();
    Scene s(64, 64);
    const auto id = s.image(uniform_image(64, 64, 128, 128, 128), 32, 32);
    auto& fx = s.add_effect(id, effect_keys::kFourColorGradient);
    fx.params[4].constant = ParamValue::color(1.0f, 0.0f, 0.0f, 1.0f);   // canto superior esquerdo
    fx.params[5].constant = ParamValue::color(0.0f, 1.0f, 0.0f, 1.0f);   // superior direito
    fx.params[6].constant = ParamValue::color(0.0f, 0.0f, 1.0f, 1.0f);   // inferior esquerdo
    fx.params[7].constant = ParamValue::color(1.0f, 1.0f, 1.0f, 1.0f);   // inferior direito
    fx.params[8].constant = ParamValue::scalar(0.0f);                    // regiões duras
    const FloatImage img = s.render();
    AUREA_CHECK(all_finite(img));
    const Vec4 tl = img.v(6, 6), tr = img.v(57, 6), bl = img.v(6, 57), br = img.v(57, 57);
    AUREA_CHECK(tl.x > 0.8f && tl.y < 0.15f && tl.z < 0.15f);
    AUREA_CHECK(tr.y > 0.8f && tr.x < 0.15f && tr.z < 0.15f);
    AUREA_CHECK(bl.z > 0.8f && bl.x < 0.15f && bl.y < 0.15f);
    AUREA_CHECK(br.x > 0.8f && br.y > 0.8f && br.z > 0.8f);
    // No meio, a mistura das quatro: nenhum canal domina como num canto.
    const Vec4 mid = img.v(32, 32);
    AUREA_CHECK(mid.x > 0.2f && mid.y > 0.2f && mid.z > 0.2f);
    // Suave: as cores se espalham — o canto continua sendo o mais parecido
    // com a cor dele.
    fx.params[8].constant = ParamValue::scalar(100.0f);
    const FloatImage soft = s.render();
    AUREA_CHECK(soft.v(6, 6).x > soft.v(6, 6).y && soft.v(6, 6).x > soft.v(6, 6).z);
    AUREA_CHECK(soft.v(6, 6).y > 0.05f);
    // Opacidade 0: a camada cinza volta.
    fx.params[10].constant = ParamValue::scalar(0.0f);
    const Vec4 gray = s.render().v(6, 6);
    AUREA_CHECK(std::fabs(gray.x - gray.y) < 1e-3f && gray.x < 0.5f);
}

AUREA_TEST(EffectPackGpu, StrokeOutlinePaintsAroundTheSilhouette) {
    AUREA_REQUIRE_GPU();
    Scene s(64, 64);
    s.comp->set_transparent_background(true);
    // Quadrado branco de 16 px no meio: a silhueta ocupa [24, 40).
    const auto id = s.image(uniform_image(16, 16, 255, 255, 255), 32, 32);
    const FloatImage plain = s.render();
    AUREA_CHECK(plain.v(44, 32).w < 0.01f);
    auto& fx = s.add_effect(id, effect_keys::kStrokeOutline);
    fx.params[0].constant = ParamValue::scalar(8.0f);                     // largura
    fx.params[1].constant = ParamValue::color(1.0f, 0.0f, 0.0f, 1.0f);    // vermelho
    // Fora: 8 px opacos em volta, nada além, o interior intocado.
    const FloatImage outside = s.render();
    AUREA_CHECK(all_finite(outside));
    for (const Vec4 p : {outside.v(44, 32), outside.v(19, 32), outside.v(32, 44), outside.v(32, 19)}) {
        AUREA_CHECK(p.w > 0.95f && p.x > 0.9f && p.y < 0.05f);
    }
    AUREA_CHECK(outside.v(50, 32).w < 0.05f && outside.v(32, 13).w < 0.05f);
    AUREA_CHECK(outside.v(32, 32).x > 0.95f && outside.v(32, 32).y > 0.95f);
    AUREA_CHECK(outside.v(37, 32).y > 0.95f);   // dentro, perto da borda: ainda branco
    // Cantos: distância EUCLIDIANA, não de xadrez — a 4,5 px de cada lado na
    // diagonal (6,4 px) está pintado; a 6,5 px de cada lado (9,2 px) não,
    // embora um núcleo quadrado de 8 px o pintasse.
    AUREA_CHECK(outside.v(44, 44).w > 0.9f);
    AUREA_CHECK(outside.v(46, 46).w < 0.1f);
    // Dentro (4 px): o traço cobre a borda interna, o miolo continua branco
    // e fora fica transparente.
    fx.params[0].constant = ParamValue::scalar(4.0f);
    fx.params[3].constant = ParamValue::scalar(2.0f);
    const FloatImage inside = s.render();
    AUREA_CHECK(inside.v(44, 32).w < 0.05f);
    AUREA_CHECK(inside.v(38, 32).x > 0.9f && inside.v(38, 32).y < 0.05f);
    AUREA_CHECK(inside.v(32, 32).y > 0.95f);
    // Centro (8 px): metade para cada lado.
    fx.params[0].constant = ParamValue::scalar(8.0f);
    fx.params[3].constant = ParamValue::scalar(1.0f);
    const FloatImage center = s.render();
    AUREA_CHECK(center.v(42, 32).w > 0.9f && center.v(42, 32).x > 0.9f);
    AUREA_CHECK(center.v(38, 32).y < 0.05f && center.v(38, 32).x > 0.9f);
    AUREA_CHECK(center.v(46, 32).w < 0.1f);
    // Suavidade: a borda externa vira rampa, sem NaN; opacidade 0 é neutra.
    fx.params[3].constant = ParamValue::scalar(0.0f);
    fx.params[2].constant = ParamValue::scalar(6.0f);
    const FloatImage soft = s.render();
    AUREA_CHECK(all_finite(soft));
    AUREA_CHECK(soft.v(48, 32).w > 0.05f && soft.v(48, 32).w < 0.95f);
    fx.params[4].constant = ParamValue::scalar(0.0f);
    AUREA_CHECK(max_abs_diff(s.render(), plain) < 1e-4f);
}

AUREA_TEST(EffectPackGpu, MatteRefineChokesAndFeathersTheSilhouette) {
    AUREA_REQUIRE_GPU();
    Scene s(64, 64);
    s.comp->set_transparent_background(true);
    const auto id = s.image(uniform_image(16, 16, 255, 255, 255), 32, 32);
    const FloatImage plain = s.render();
    auto& fx = s.add_effect(id, effect_keys::kMatteRefine);
    AUREA_CHECK(max_abs_diff(s.render(), plain) < 1e-4f);
    // Encolher 4 px: a borda some, o miolo fica.
    fx.params[0].constant = ParamValue::scalar(4.0f);
    const FloatImage choked = s.render();
    AUREA_CHECK(choked.v(38, 32).w < 0.1f && choked.v(32, 32).w > 0.95f);
    // Crescer 4 px: 2 px fora da borda passa a ser opaco.
    fx.params[0].constant = ParamValue::scalar(-4.0f);
    const FloatImage grown = s.render();
    AUREA_CHECK(grown.v(42, 32).w > 0.9f && grown.v(50, 32).w < 0.1f);
    // Suavizar: a borda vira rampa.
    fx.params[0].constant = ParamValue::scalar(0.0f);
    fx.params[1].constant = ParamValue::scalar(6.0f);
    const FloatImage feathered = s.render();
    AUREA_CHECK(all_finite(feathered));
    AUREA_CHECK(feathered.v(40, 32).w > 0.1f && feathered.v(40, 32).w < 0.9f && feathered.v(32, 32).w > 0.9f);
    // Mostrar máscara: cinza opaco do alfa, dentro da região da camada
    // (suavizada, ela vai de 15 a 49).
    fx.params[2].constant = ParamValue::boolean(true);
    const FloatImage matte = s.render();
    AUREA_CHECK(matte.v(32, 32).w > 0.99f && matte.v(32, 32).x > 0.9f);
    AUREA_CHECK(matte.v(17, 32).w > 0.99f && matte.v(17, 32).x < 0.05f);
}

AUREA_TEST(EffectPackGpu, AudioSpectrumReactsToATestTone) {
    AUREA_REQUIRE_GPU();
    Scene s(128, 64);
    s.comp->set_transparent_background(true);
    // Vídeo com uma senoide de 1 kHz (e 2 kHz no outro canal) durante 10 s.
    SyntheticConfig cfg;
    cfg.width = 128;
    cfg.height = 64;
    cfg.audioRate = 48000;
    cfg.audioFreq = 1000.0;
    cfg.audioSeconds = 10.0;
    const auto id = s.video(cfg, 64, 32);
    Asset* asset = s.project.asset(s.comp->layer(id)->source);
    AUREA_CHECK(asset != nullptr);
    if (asset) {
        asset->audio.channels = 2;
        asset->audio.sampleRate = 48000;
        asset->audio.sampleCount = FrameIndex{480000};
    }
    auto& fx = s.add_effect(id, effect_keys::kAudioSpectrum);
    fx.params[1].constant = ParamValue::scalar(16.0f);          // faixas: 8 px cada
    fx.params[2].constant = ParamValue::vec2(0.0f, 0.95f);      // caminho perto da base
    fx.params[3].constant = ParamValue::vec2(1.0f, 0.95f);
    fx.params[4].constant = ParamValue::scalar(40.0f);          // altura máxima
    fx.params[5].constant = ParamValue::scalar(6.0f);           // espessura
    fx.params[6].constant = ParamValue::scalar(0.0f);           // sem suavidade
    const FloatImage img = s.render(FrameIndex{30});
    AUREA_CHECK(all_finite(img));
    // 1 kHz cai na faixa 8 (16 faixas logarítmicas de 30 Hz a 16 kHz): a
    // barra dela, a −12 dB do fundo de escala, sobe ~30 px do caminho.
    AUREA_CHECK(img.v(68, 45).w > 0.9f);
    AUREA_CHECK(img.v(68, 45).x < 0.5f && img.v(68, 45).z > 0.5f);   // cor de dentro
    AUREA_CHECK(img.v(20, 45).w < 0.05f);    // faixa 2 (graves): silêncio
    AUREA_CHECK(img.v(68, 10).w < 0.05f);    // além da altura da barra
    AUREA_CHECK(img.v(63, 45).w < 0.05f);    // ao lado da barra, fora da espessura
    // Sem compor, a camada sumiu; compondo, o vídeo volta por baixo.
    AUREA_CHECK(img.v(100, 20).w < 0.05f);
    fx.params[13].constant = ParamValue::boolean(true);
    const FloatImage over = s.render(FrameIndex{30});
    AUREA_CHECK(over.v(100, 20).w > 0.95f);
    AUREA_CHECK(over.v(68, 45).w > 0.9f);
    // Determinístico: o mesmo quadro dá os mesmos bits; outro quadro da
    // mesma senoide dá as mesmas barras (o tom é constante).
    AUREA_CHECK(max_abs_diff(s.render(FrameIndex{30}), over) < 1e-4f);
    AUREA_CHECK(max_abs_diff(s.render(FrameIndex{31}), over) < 0.05f);
    // Sensibilidade 0: nada sobe; "só esta camada" num vídeo com som ainda toca.
    fx.params[13].constant = ParamValue::boolean(false);
    fx.params[14].constant = ParamValue::scalar(0.0f);
    AUREA_CHECK(s.render(FrameIndex{30}).v(68, 45).w < 0.05f);
    fx.params[14].constant = ParamValue::scalar(100.0f);
    fx.params[0].constant = ParamValue::scalar(1.0f);
    AUREA_CHECK(s.render(FrameIndex{30}).v(68, 45).w > 0.9f);
    // Linhas e pontos: finitos e com desenho.
    for (const f32 mode : {1.0f, 2.0f}) {
        fx.params[10].constant = ParamValue::scalar(mode);
        const FloatImage shape = s.render(FrameIndex{30});
        AUREA_CHECK(all_finite(shape));
        f32 alpha = 0.0f;
        for (u32 y = 0; y < 64; ++y) for (u32 x = 0; x < 128; ++x) alpha += shape.v(x, y).w;
        AUREA_CHECK(alpha > 20.0f);
    }
}

// -----------------------------------------------------------------------------
// VHS (Estilizar): índices dos parâmetros na ordem declarada.
// -----------------------------------------------------------------------------
namespace {

enum : u32 { kVhsIntensity = 0, kVhsBleed, kVhsSoften, kVhsNoise, kVhsScanlines, kVhsTracking, kVhsJitter,
             kVhsTone, kVhsSaturation, kVhsVignette, kVhsOverlay, kVhsShowTime, kVhsLabel, kVhsOsdColor,
             kVhsOsdSize, kVhsSeed };

/// Tira tudo que mexe com o tempo ou com a cor, para um teste isolar uma peça.
void vhs_quiet(EffectInstance& fx) {
    for (const u32 i : {kVhsSoften, kVhsNoise, kVhsScanlines, kVhsTracking, kVhsJitter, kVhsTone, kVhsVignette})
        fx.params[i].constant = ParamValue::scalar(0.0f);
    fx.params[kVhsSaturation].constant = ParamValue::scalar(100.0f);
}

/// Pixels brancos (todos os canais altos, sem tinta) num retângulo.
u32 vhs_white_pixels(const FloatImage& img, u32 x0, u32 y0, u32 x1, u32 y1) {
    u32 n = 0;
    for (u32 y = y0; y < y1; ++y) for (u32 x = x0; x < x1; ++x) {
        const Vec4 v = img.v(x, y);
        if (std::min({v.x, v.y, v.z}) > 0.7f && std::fabs(v.x - v.z) < 0.15f) ++n;
    }
    return n;
}

f32 vhs_region_diff(const FloatImage& a, const FloatImage& b, u32 x0, u32 y0, u32 x1, u32 y1) {
    f32 d = 0.0f;
    for (u32 y = y0; y < y1; ++y) for (u32 x = x0; x < x1; ++x)
        for (int c = 0; c < 4; ++c) d = std::max(d, std::fabs(a.at(x, y)[c] - b.at(x, y)[c]));
    return d;
}

/// Cartão colorido para o lookdev: céu de fim de tarde, sol, rosto, morros e
/// barras de cor — saturação e bordas duras onde o VHS mais aparece.
ImagePixels vhs_test_card(u32 w, u32 h) {
    ImagePixels px = uniform_image(w, h, 0, 0, 0);
    for (u32 y = 0; y < h; ++y) for (u32 x = 0; x < w; ++x) {
        u8* p = &px.rgba[(static_cast<usize>(y) * w + x) * 4];
        const f32 fx = static_cast<f32>(x) / static_cast<f32>(w), fy = static_cast<f32>(y) / static_cast<f32>(h);
        f32 r = 40.0f + 215.0f * std::min(1.0f, fy * 1.5f), g = 50.0f + 110.0f * fy, b = 190.0f - 110.0f * fy;
        const auto in_circle = [&](f32 cx, f32 cy, f32 rad) {
            const f32 dx = (fx - cx) * static_cast<f32>(w), dy = (fy - cy) * static_cast<f32>(h);
            return dx * dx + dy * dy < rad * rad * static_cast<f32>(h) * static_cast<f32>(h);
        };
        if (in_circle(0.74f, 0.36f, 0.11f)) { r = 255; g = 214; b = 90; }
        if (fy > 0.60f + 0.05f * std::sin(fx * 9.0f)) { r = 40; g = 150.0f + 40.0f * fx; b = 60; }
        if (in_circle(0.30f, 0.46f, 0.12f)) { r = 232; g = 172; b = 138; }
        if (fx > 0.20f && fx < 0.40f && fy > 0.58f && fy < 0.80f) { r = 210; g = 30; b = 40; }
        if (fy > 0.82f) {
            static const u8 kBars[7][3] = {{191, 191, 191}, {191, 191, 0}, {0, 191, 191}, {0, 191, 0},
                                           {191, 0, 191}, {191, 0, 0}, {0, 0, 191}};
            const u32 bar = std::min(6u, static_cast<u32>(fx * 7.0f));
            r = kBars[bar][0]; g = kBars[bar][1]; b = kBars[bar][2];
        }
        p[0] = static_cast<u8>(std::clamp(r, 0.0f, 255.0f));
        p[1] = static_cast<u8>(std::clamp(g, 0.0f, 255.0f));
        p[2] = static_cast<u8>(std::clamp(b, 0.0f, 255.0f));
    }
    return px;
}

} // namespace

AUREA_TEST(EffectPackGpu, VhsBleedShiftsColorEdgesOnlyToTheRight) {
    AUREA_REQUIRE_GPU();
    Scene s(96, 48);
    // Cinza | vermelho | cinza: duas bordas de cor, uma de cada lado.
    ImagePixels img = uniform_image(96, 48, 128, 128, 128);
    for (u32 y = 0; y < 48; ++y) for (u32 x = 32; x < 64; ++x) {
        u8* p = &img.rgba[(static_cast<usize>(y) * 96 + x) * 4];
        p[0] = 220; p[1] = 40; p[2] = 40;
    }
    const auto id = s.image(std::move(img), 48, 24);
    auto& fx = s.add_effect(id, effect_keys::kVhsLook);
    vhs_quiet(fx);
    fx.params[kVhsOverlay].constant = ParamValue::scalar(0.0f);
    fx.params[kVhsShowTime].constant = ParamValue::boolean(false);
    fx.params[kVhsBleed].constant = ParamValue::scalar(0.0f);
    const FloatImage sharp = s.render(FrameIndex{4});
    fx.params[kVhsBleed].constant = ParamValue::scalar(12.0f);
    const FloatImage bled = s.render(FrameIndex{4});
    AUREA_CHECK(all_finite(bled));
    const auto redness = [](const Vec4& v) { return v.x - v.y; };
    for (u32 y = 8; y < 40; y += 7) {
        // À direita da borda vermelho→cinza, o vermelho escorre para dentro.
        for (u32 x = 65; x < 70; ++x) AUREA_CHECK(redness(bled.v(x, y)) > redness(sharp.v(x, y)) + 0.05f);
        // A borda cinza→vermelho também anda para a direita: o começo do
        // vermelho fica mais pálido...
        AUREA_CHECK(redness(bled.v(33, y)) < redness(sharp.v(33, y)) - 0.05f);
        // ...e NADA escorre para a esquerda: antes de cada borda, intacto.
        for (u32 x = 24; x < 32; ++x) AUREA_CHECK(near4(bled.v(x, y), sharp.v(x, y), 2e-3f));
        for (u32 x = 58; x < 64; ++x) AUREA_CHECK(near4(bled.v(x, y), sharp.v(x, y), 2e-3f));
    }
}

AUREA_TEST(EffectPackGpu, VhsOsdPlayDrawsWhitePixelsTopLeft) {
    AUREA_REQUIRE_GPU();
    Scene s(256, 144);
    const auto id = s.image(uniform_image(256, 144, 40, 40, 40), 128, 72);
    auto& fx = s.add_effect(id, effect_keys::kVhsLook);
    fx.params[kVhsTracking].constant = ParamValue::scalar(0.0f);   // sem chuvisco branco
    fx.params[kVhsOsdSize].constant = ParamValue::scalar(300.0f);
    const FloatImage play = s.render(FrameIndex{12});
    AUREA_CHECK(all_finite(play));
    const u32 lit = vhs_white_pixels(play, 0, 0, 144, 48);
    std::printf("\n    VHS: %u pixels brancos no alto a esquerda com PLAY", lit);
    AUREA_CHECK(lit > 60);
    // O ▶ fica depois de "PLAY": a metade direita do texto também acende.
    AUREA_CHECK(vhs_white_pixels(play, 110, 0, 144, 48) > 10);
    // O canto de cima à direita não tem OSD.
    AUREA_CHECK(vhs_white_pixels(play, 160, 0, 256, 48) == 0);
    // Sem sobreposição, nada branco no alto à esquerda.
    fx.params[kVhsOverlay].constant = ParamValue::scalar(0.0f);
    AUREA_CHECK(vhs_white_pixels(s.render(FrameIndex{12}), 0, 0, 144, 48) == 0);
    // REC e PAUSE também escrevem ali.
    for (const f32 mode : {2.0f, 3.0f}) {
        fx.params[kVhsOverlay].constant = ParamValue::scalar(mode);
        AUREA_CHECK(vhs_white_pixels(s.render(FrameIndex{12}), 0, 0, 144, 48) > 40);
    }
}

AUREA_TEST(EffectPackGpu, VhsTimeDigitsFollowTheLayerLocalTime) {
    AUREA_REQUIRE_GPU();
    const f64 fps = 30.0;
    Scene s(256, 144, fps);
    s.comp->set_duration(FrameIndex{2000});
    const auto id = s.image(uniform_image(256, 144, 60, 70, 90), 128, 72);
    auto& fx = s.add_effect(id, effect_keys::kVhsLook);
    vhs_quiet(fx);   // só os dígitos dependem do quadro
    fx.params[kVhsOsdSize].constant = ParamValue::scalar(300.0f);
    const FloatImage t0 = s.render(FrameIndex{0});
    const FloatImage t27 = s.render(FrameIndex{static_cast<i64>(fps * 27.0)});
    AUREA_CHECK(all_finite(t0) && all_finite(t27));
    // 00:00:00 → 00:00:27: os dígitos embaixo à direita mudam...
    const f32 digits = vhs_region_diff(t0, t27, 128, 96, 256, 144);
    std::printf("\n    VHS: diferenca dos digitos 0 s x 27 s = %.3f", digits);
    AUREA_CHECK(digits > 0.5f);
    // ...o PLAY e o SP não.
    AUREA_CHECK(vhs_region_diff(t0, t27, 0, 0, 256, 60) < 1e-4f);
    AUREA_CHECK(vhs_region_diff(t0, t27, 0, 96, 100, 144) < 1e-4f);
    // Dentro do mesmo segundo, o relógio não anda.
    AUREA_CHECK(max_abs_diff(s.render(FrameIndex{static_cast<i64>(fps * 27.0) + 1}), t27) < 1e-5f);
    // Sem o tempo, o canto de baixo à direita não muda com o quadro.
    fx.params[kVhsShowTime].constant = ParamValue::boolean(false);
    AUREA_CHECK(vhs_region_diff(s.render(FrameIndex{0}), s.render(FrameIndex{static_cast<i64>(fps * 27.0)}),
                                128, 96, 256, 144) < 1e-4f);
}

AUREA_TEST(EffectPackGpu, VhsSameFrameRendersIdentically) {
    AUREA_REQUIRE_GPU();
    Scene s(128, 72);
    const auto id = s.image(reference_image(128, 72), 64, 36);
    const FloatImage plain = s.render(FrameIndex{7});
    auto& fx = s.add_effect(id, effect_keys::kVhsLook);
    const FloatImage a = s.render(FrameIndex{7});
    AUREA_CHECK(all_finite(a));
    AUREA_CHECK(max_abs_diff(a, plain) > 0.05f);                     // o padrão já é VHS
    AUREA_CHECK(max_abs_diff(s.render(FrameIndex{7}), a) < 1e-5f);   // mesmos bits
    AUREA_CHECK(max_abs_diff(s.render(FrameIndex{8}), a) > 0.01f);   // o ruído anda
    // Outra semente: outro sorteio no mesmo quadro.
    fx.params[kVhsSeed].constant = ParamValue::scalar(7.0f);
    AUREA_CHECK(max_abs_diff(s.render(FrameIndex{7}), a) > 0.01f);
    // Intensidade 0 é neutra.
    fx.params[kVhsIntensity].constant = ParamValue::scalar(0.0f);
    AUREA_CHECK(max_abs_diff(s.render(FrameIndex{7}), plain) < 1e-4f);
}

AUREA_TEST(EffectPackGpu, VhsDefaultLookdev) {
    AUREA_REQUIRE_GPU();
    // O padrão num cartão colorido, aos 27 s. AUREA_LOOKDEV_DIR=<pasta> grava
    // vhs_default.png (e o original) para olhar.
    const u32 w = 960, h = 540;
    Scene s(w, h, 30.0);
    s.comp->set_duration(FrameIndex{2000});
    const auto id = s.image(vhs_test_card(w, h), w * 0.5f, h * 0.5f);
    const FloatImage source = s.render(FrameIndex{810});
    (void)s.add_effect(id, effect_keys::kVhsLook);
    const FloatImage look = s.render(FrameIndex{810});
    AUREA_CHECK(all_finite(look));
    AUREA_CHECK(max_abs_diff(look, source) > 0.1f);
    if (const char* dir = std::getenv("AUREA_LOOKDEV_DIR"); dir && *dir) {
        AUREA_CHECK(write_png(std::string(dir) + "/vhs_default.png", look.encoded()));
        (void)write_png(std::string(dir) + "/vhs_source.png", source.encoded());
    }
}

AUREA_TEST(Gpu, ChromaKeyMatteControlsKeepAlphaAndRespondToGamma) {
    AUREA_REQUIRE_GPU();
    Scene s(64, 32);
    s.comp->set_transparent_background(true);
    auto pixels = uniform_image(64, 32, 25, 184, 56);
    for (u32 y=0; y<32; ++y) for (u32 x=0; x<64; ++x) {
        auto* p = &pixels.rgba[(y*64+x)*4];
        p[0] = static_cast<u8>(25 + x*3); p[1] = static_cast<u8>(184 - x); p[2] = 56;
    }
    auto id = s.image(std::move(pixels), 32, 16);
    auto& fx = s.add_effect(id, effect_keys::kChromaKey);
    fx.params[1].constant.v[0] = 5.f;
    fx.params[2].constant.v[0] = 60.f;
    const auto normal = s.render();
    fx.params[6].constant.v[0] = 2.f;
    const auto gamma = s.render();
    bool changed = false;
    for (u32 x=3; x<61; ++x) {
        AUREA_CHECK(gamma.v(x,16).w + .002f >= normal.v(x,16).w);
        if (gamma.v(x,16).w > normal.v(x,16).w + .05f) changed = true;
    }
    AUREA_CHECK(changed);
    fx.params[7].constant.v[0] = 1.f;
    const auto matte = s.render();
    AUREA_CHECK(matte.v(10,16).w > .99f);
    AUREA_CHECK(std::abs(matte.v(30,16).x - matte.v(30,16).y) < .002f);
    fx.params[7].constant.v[0] = 2.f;
    const auto spill = s.render();
    AUREA_CHECK(spill.v(10,16).w > .99f);
    fx.params[7].constant.v[0] = 0.f;
    fx.params[4].constant.v[0] = 90.f;
    const auto clean = s.render();
    AUREA_CHECK(clean.v(10,16).w <= normal.v(10,16).w + .001f);
}

AUREA_TEST(Gpu, MasksMatteAndKeysSurviveSaveAndReopen) {
    AUREA_REQUIRE_GPU();
    Scene3DRig rig(256, 144);
    auto a = rig.e.add_shape(0);
    auto b = rig.e.add_shape(1);
    AUREA_CHECK(a.ok() && b.ok());
    if (!a.ok() || !b.ok()) return;
    Composition* comp = rig.e.project()->timeline().composition(rig.e.project()->timeline().current());
    const Rect box = comp->layer(LayerId::unpack(*a))->shape.bounds;
    const f32 w = box.w, h = box.h;
    // Losango com tangentes (bezier), feather e expansão; caminho animado.
    const f32 p0[4 * 6] = {w * 0.5f, 0, -8, 0, 8, 0,   w, h * 0.5f, 0, -8, 0, 8,   w * 0.5f, h, 8, 0, -8, 0,   0, h * 0.5f, 0, 8, 0, -8};
    const i32 mid = rig.e.add_mask(*a, p0, 4, true);
    AUREA_CHECK(mid >= 0);
    AUREA_CHECK(rig.e.set_mask_props(*a, static_cast<u32>(mid), 0, false, 6.0f, 2.0f, 0.9f));
    seek_frame(rig.e, 0);
    bool keyed = false;
    AUREA_CHECK(rig.e.toggle_mask_path_key(*a, static_cast<u32>(mid), &keyed) && keyed);
    seek_frame(rig.e, 20);
    f32 p1[4 * 6];
    for (int i = 0; i < 24; ++i) p1[i] = p0[i] * ((i % 6) < 2 ? 0.6f : 1.0f);
    AUREA_CHECK(rig.e.set_mask_path(*a, static_cast<u32>(mid), p1, 4, true, true));
    // Track matte por luma na elipse, e chave de croma na camada.
    AUREA_CHECK(rig.e.set_track_matte(*a, *b, 3));
    Command fx;
    fx.type = CommandType::EffectAdd;
    fx.effect_add.layer = LayerId::unpack(*a);
    fx.effect_add.effectType = effect_type_id(effect_keys::kChromaKey);
    AUREA_CHECK(rig.e.apply_command(fx).ok());
    std::vector<f32> q(rig.e.query_masks(*a, nullptr, 0));
    AUREA_CHECK(rig.e.query_masks(*a, q.data(), static_cast<u32>(q.size())) == q.size());
    AUREA_CHECK(q.size() > 7 && q[6] == 1.0f && q[7 + 8] == 2.0f);   // 1 máscara, 2 keys
    seek_frame(rig.e, 10);
    const Image8 before = rig.capture(256);
    const f32 cov = coverage(before);
    const std::string path = std::string(std::getenv("TEMP") ? std::getenv("TEMP") : ".") + "/aurea_teste_mascaras.aurea";
    AUREA_CHECK(rig.e.save_project(path.c_str()).ok());
    AUREA_CHECK(rig.e.load_project(path.c_str()).ok());
    seek_frame(rig.e, 10);
    const Image8 after = rig.capture(256);
    u64 matte = 0;
    u32 mode = 0;
    AUREA_CHECK(rig.e.query_track_matte(*a, matte, mode) && matte == *b && mode == 3);
    const u32 diff = max_diff(before, after);
    std::printf("    salvo e reaberto: cobertura %.4f, diferenca maxima %u\n", cov, diff);
    AUREA_CHECK(cov > 0.005f);
    AUREA_CHECK_EQ(diff, 0u);
    std::remove(path.c_str());
}

AUREA_TEST(Gpu, TextStaysVisibleAcrossRepeatedFrames) {
    AUREA_REQUIRE_GPU();
    Scene3DRig rig(640, 360);
    auto tid = rig.e.add_text("Texto");
    AUREA_CHECK(tid.ok());
    f32 c[6];
    for (int i = 0; i < 6; ++i) c[i] = coverage(rig.capture(640));
    std::printf("    cobertura por quadro: %.4f %.4f %.4f %.4f %.4f %.4f\n", c[0], c[1], c[2], c[3], c[4], c[5]);
    for (int i = 0; i < 6; ++i) AUREA_CHECK(c[i] > 0.002f && std::fabs(c[i] - c[0]) < 1e-6f);
}

AUREA_TEST(Gpu, ShapeSizeAndRadiusAnimateWithKeyframes) {
    AUREA_REQUIRE_GPU();
    Scene3DRig rig(400, 400);
    auto id = rig.e.add_shape(1);   // quadrado
    AUREA_CHECK(id.ok());
    Composition* comp = rig.e.project()->timeline().composition(rig.e.project()->timeline().current());
    Layer* l = comp->layer(LayerId::unpack(*id));
    AUREA_CHECK(rig.e.set_shape_param(*id, 5, 100.0f, false));
    AUREA_CHECK(rig.e.set_shape_param(*id, 6, 100.0f, false));
    const Box8 small = lit_box(rig.capture(400));
    // Keyframe no quadro 0 e outro no 10 com o dobro do tamanho.
    AUREA_CHECK(rig.e.toggle_shape_param_key(*id, 5));
    AUREA_CHECK(rig.e.toggle_shape_param_key(*id, 6));
    Command seek;
    seek.type = CommandType::PlaybackSeek;
    seek.seek.time = tick_at(FrameIndex{10}, 30.0);
    AUREA_CHECK(rig.e.apply_command(seek).ok());
    AUREA_CHECK(rig.e.set_shape_param(*id, 5, 200.0f, false));
    AUREA_CHECK(rig.e.set_shape_param(*id, 6, 200.0f, false));
    const Box8 big = lit_box(rig.capture(400));
    seek.seek.time = tick_at(FrameIndex{5}, 30.0);
    AUREA_CHECK(rig.e.apply_command(seek).ok());
    const Box8 mid = lit_box(rig.capture(400));
    f32 v[Engine::kShapeParamFloats];
    AUREA_CHECK_EQ(rig.e.query_shape_params(*id, v, Engine::kShapeParamFloats), Engine::kShapeParamFloats);
    std::printf("    forma animada: %ux%u -> %ux%u (meio %ux%u), centro %u,%u; bits anim %.0f\n", small.w(), small.h(), big.w(), big.h(),
                mid.w(), mid.h(), (mid.x0 + mid.x1) / 2, (mid.y0 + mid.y1) / 2, v[Engine::kShapeParamCount]);
    AUREA_CHECK(big.w() >= small.w() * 2 - 3 && big.w() <= small.w() * 2 + 3);
    AUREA_CHECK(mid.w() > small.w() + 20 && mid.w() < big.w() - 20);
    // O centro fica no lugar enquanto o tamanho cresce.
    AUREA_CHECK(std::abs(static_cast<int>((mid.x0 + mid.x1) / 2) - 200) <= 2);
    AUREA_CHECK(std::abs(static_cast<int>((mid.y0 + mid.y1) / 2) - 200) <= 2);
    // Bits de animado logo depois dos kShapeParamCount valores.
    AUREA_CHECK(static_cast<u32>(v[Engine::kShapeParamCount]) == ((1u << 5) | (1u << 6)));
    // Salvar e reabrir mantém a animação da forma.
    const std::string path = std::string(std::getenv("TEMP") ? std::getenv("TEMP") : ".") + "/aurea_teste_forma.aurea";
    AUREA_CHECK(rig.e.save_project(path.c_str()).ok());
    AUREA_CHECK(rig.e.load_project(path.c_str()).ok());
    AUREA_CHECK(rig.e.apply_command(seek).ok());
    const Box8 again = lit_box(rig.capture(400));
    AUREA_CHECK(again.w() == mid.w() && again.h() == mid.h());
    std::remove(path.c_str());
    (void)l;
}

// =============================================================================
// Prévia de efeito (Fase 7.3 §13–§15)
//
// A cartela de demonstração roda o efeito REAL. O que se testa aqui não é a
// arte da cartela: é que a prévia sai com o tamanho pedido, com alfa cheio, e
// que ela MUDA quando o efeito faz algo — uma prévia que devolvesse a cartela
// intacta para todo efeito seria uma prévia que mente.
// =============================================================================
AUREA_TEST(Gpu, EffectPreviewRendersThePlateAtTheRequestedSize) {
    AUREA_REQUIRE_GPU();
    Gpu& g = gpu();
    std::vector<u8> rgba;
    AUREA_CHECK(g.renderer.render_effect_preview(g.effects, effect_type_id(effect_keys::kExposure), 160, 100, rgba).ok());
    AUREA_CHECK_EQ(rgba.size(), static_cast<usize>(160) * 100 * 4);
    usize opaque = 0;
    for (usize i = 3; i < rgba.size(); i += 4) if (rgba[i] == 255) ++opaque;
    AUREA_CHECK_EQ(opaque, static_cast<usize>(160) * 100);   // a cartela é opaca
    // A cartela tem conteúdo: se saísse preta, nenhuma prévia diria nada.
    usize bright = 0;
    for (usize i = 0; i < rgba.size(); i += 4) if (rgba[i] > 40) ++bright;
    AUREA_CHECK(bright > 100);
}

AUREA_TEST(Gpu, EffectPreviewShowsWhatTheEffectDoes) {
    AUREA_REQUIRE_GPU();
    Gpu& g = gpu();
    std::vector<u8> mild;
    std::vector<u8> sharp;
    AUREA_CHECK(g.renderer.render_effect_preview(g.effects, effect_type_id(effect_keys::kGaussianBlur), 160, 100, mild).ok());
    AUREA_CHECK(g.renderer.render_effect_preview(g.effects, effect_type_id(effect_keys::kGaussianBlur), 160, 100, sharp).ok());
    // Determinística: a cartela é gerada no shader, sem estado escondido.
    AUREA_CHECK(mild == sharp);

    std::vector<u8> crisp;
    AUREA_CHECK(g.renderer.render_effect_preview(g.effects, effect_type_id(effect_keys::kSharpen), 160, 100, crisp).ok());
    // As prévias usam os VALORES DE DEMONSTRAÇÃO, não o padrão neutro: se
    // saíssem iguais, a prévia não estaria mostrando nada (§13).
    AUREA_CHECK(mild != crisp);

    // Energia de borda: soma do salto de luma entre pixels vizinhos. Desfocar
    // TEM de baixar isto, e não afiar. É a medida de "o efeito apareceu".
    const u32 w = 160;
    auto edge_energy = [w](const std::vector<u8>& px) {
        f64 e = 0.0;
        const u32 h = static_cast<u32>(px.size() / 4) / w;
        for (u32 y = 0; y < h; ++y) {
            for (u32 x = 1; x < w; ++x) {
                const usize a = (static_cast<usize>(y) * w + x) * 4;
                e += std::fabs(static_cast<f64>(px[a]) - static_cast<f64>(px[a - 4]));
            }
        }
        return e;
    };
    AUREA_CHECK(edge_energy(mild) < edge_energy(crisp));
}

AUREA_TEST(Gpu, EffectPreviewRefusesWhatOneFrameCannotShow) {
    AUREA_REQUIRE_GPU();
    Gpu& g = gpu();
    std::vector<u8> rgba;
    // Eco precisa de uma SEQUÊNCIA: um quadro solto não o representa, e a UI
    // prefere a cartela genérica a uma imagem que mentiria.
    const Status s = g.renderer.render_effect_preview(g.effects, effect_type_id(effect_keys::kEchoTrail), 96, 60, rgba);
    AUREA_CHECK(!s.ok());
    std::vector<u8> none;
    AUREA_CHECK(!g.renderer.render_effect_preview(g.effects, 0u, 96, 60, none).ok());
    AUREA_CHECK(!g.renderer.render_effect_preview(g.effects, effect_type_id(effect_keys::kGaussianBlur), 0, 60, none).ok());
}

// =============================================================================
// A PRÉVIA DE TODO O CATÁLOGO (Fase 7.3 §13)
//
// Um efeito novo sem prévia é um cartão cinza no navegador — e, pior, é um
// efeito cujo shader provavelmente não compila. Este teste percorre o catálogo
// INTEIRO e exige que cada efeito ou desenhe a cartela, ou seja de uma classe
// que um quadro solto não representa (temporal/global) e que a classe esteja
// declarada como tal.
//
// É o teste que pega o erro mais fácil de cometer ao acrescentar um efeito:
// registrar sem que o passe monte, ou montar um uniforme com o layout errado.
// =============================================================================
AUREA_TEST(Gpu, EveryCatalogEffectEitherRendersAPreviewOrSaysWhyNot) {
    AUREA_REQUIRE_GPU();
    Gpu& g = gpu();
    std::vector<u8> rgba;
    u32 rendered = 0, refused = 0;
    for (u32 i = 0; i < g.effects.count(); ++i) {
        const Effect& e = g.effects.at(i);
        rgba.clear();
        const Status s = g.renderer.render_effect_preview(g.effects, e.type_id(), 96, 60, rgba);
        // Com ilustração (b7bd9a2d1, 1.1.5) o catálogo mostra o desenho e nunca pede esta
        // prévia: a Extrusão, por exemplo, precisa do contorno de uma camada.
        const bool structural = e.effect_class() == EffectClass::Temporal
                             || e.effect_class() == EffectClass::Global
                             || !effect_thumb_art(e.info().key).empty();
        if (s.ok()) {
            if (rgba.size() != static_cast<usize>(96) * 60 * 4) {
                std::printf("\n    '%s' devolveu %zu bytes", e.info().name, rgba.size());
            }
            AUREA_CHECK(rgba.size() == static_cast<usize>(96) * 60 * 4);
            ++rendered;
        } else {
            if (!structural) {
                std::printf("\n    '%s' nao desenhou a previa: %s", e.info().name, s.message().data());
            }
            AUREA_CHECK_MSG(structural, "efeito sem previa e sem motivo estrutural");
            ++refused;
        }
    }
    std::printf("(previas: %u desenhadas, %u recusadas por classe) ", rendered, refused);
    // Um catálogo em que quase nada desenha não é um catálogo.
    AUREA_CHECK(rendered > g.effects.count() * 3 / 4);
}

// =============================================================================
// A PRÉVIA ANIMADA (docs/diagnostico/efeitos-imagem-feed.md §3.2)
//
// Percorre o registro INTEIRO, nas três cenas que não dependem da foto do app,
// e exige de cada efeito uma sequência com todos os quadros do tamanho pedido,
// opacos e com conteúdo. Na cartela (fonte parada para quem não é de tempo),
// todo efeito que a sequência ANIMA — de tempo, com histórico ou com um
// parâmetro varrido — tem de ter quadros diferentes entre si: uma prévia
// "animada" que repete o mesmo quadro mente tanto quanto uma cartela vazia.
// =============================================================================
namespace {
u32 distinct_frames(const std::vector<u8>& all, usize frameBytes, u32 frames) {
    u32 distinct = frames ? 1u : 0u;
    for (u32 i = 1; i < frames; ++i) {
        bool fresh = true;
        for (u32 j = 0; j < i && fresh; ++j)
            fresh = std::memcmp(all.data() + i * frameBytes, all.data() + j * frameBytes, frameBytes) != 0;
        if (fresh) ++distinct;
    }
    return distinct;
}
bool frame_has_content(const u8* px, usize pixels) {
    usize lit = 0;
    for (usize i = 0; i < pixels; ++i) {
        if (px[i * 4 + 3] != 255) return false;   // a comparação sai opaca
        if (std::max({px[i * 4], px[i * 4 + 1], px[i * 4 + 2]}) > 12) ++lit;
    }
    return lit > pixels / 50;
}
} // namespace

AUREA_TEST(Gpu, EffectPreviewSceneIsProceduralPeriodicAndMoving) {
    for (const EffectPreviewScene scene : {EffectPreviewScene::Shapes, EffectPreviewScene::LowLight}) {
        std::vector<u8> a, b, c;
        effect_preview_procedural_scene(scene, 96, 60, 18.0, 32.0, a);
        effect_preview_procedural_scene(scene, 96, 60, 18.0 + 32.0, 32.0, b);
        effect_preview_procedural_scene(scene, 96, 60, 26.0, 32.0, c);
        AUREA_CHECK_EQ(a.size(), static_cast<usize>(96) * 60 * 4);
        AUREA_CHECK(a == b);   // periódica: o laço fecha sem salto
        AUREA_CHECK(a != c);   // e anda
        AUREA_CHECK(frame_has_content(a.data(), 96 * 60));
    }
}

AUREA_TEST(Gpu, EveryCatalogEffectRendersAnAnimatedPreviewSequence) {
    AUREA_REQUIRE_GPU();
    Gpu& g = gpu();
    g.renderer.set_effect_preview_source({}, 0, 0);
    constexpr u32 N = 12;
    // A cartela no tamanho do cartão de aparelho de entrada (160×100): é nela
    // que se cobra o movimento. As outras cenas, menores (só "sai e tem conteúdo").
    struct Pass { EffectPreviewScene scene; u32 w, h; };
    constexpr Pass passes[] = {{EffectPreviewScene::Plate, 160, 100}, {EffectPreviewScene::Shapes, 64, 40},
                               {EffectPreviewScene::LowLight, 64, 40}};
    // Referência do "nada acontece": o quadro estático de um controle de
    // expressão (não desenha) sobre a cartela parada, repetido N vezes.
    std::vector<u8> inertFrame, inertRef;
    AUREA_CHECK(g.renderer.render_effect_preview(g.effects, effect_type_id(effect_keys::kCheckboxControl), 160, 100,
                                                 inertFrame, true).ok());
    for (u32 f = 0; f < N; ++f) inertRef.insert(inertRef.end(), inertFrame.begin(), inertFrame.end());
    u32 sequences = 0, animated = 0, failed = 0;
    std::vector<std::string> still, inert, generators;
    std::vector<u8> all;
    for (u32 i = 0; i < g.effects.count(); ++i) {
        const Effect& e = g.effects.at(i);
        // Com ilustração (b7bd9a2d1, 1.1.5) o motor não anima a ficha.
        if (!effect_thumb_art(e.info().key).empty()) continue;
        for (const Pass& pass : passes) {
            const usize frameBytes = static_cast<usize>(pass.w) * pass.h * 4;
            all.clear();
            EffectPreviewSequenceInfo info;
            const Status s = g.renderer.render_effect_preview_sequence(g.effects, e.type_id(), pass.w, pass.h, N,
                                                                       pass.scene, all, &info);
            if (!s.ok()) {
                std::printf("\n    '%s' (cena %u) sem sequencia: %s", e.info().key, static_cast<u32>(pass.scene),
                            s.message().data());
                ++failed;
                continue;
            }
            ++sequences;
            AUREA_CHECK_EQ(info.frames, N);
            AUREA_CHECK_EQ(all.size(), frameBytes * N);
            if (all.size() != frameBytes * N) { ++failed; continue; }
            for (u32 f = 0; f < N; ++f) {
                if (!frame_has_content(all.data() + f * frameBytes, static_cast<usize>(pass.w) * pass.h)) {
                    std::printf("\n    '%s' (cena %u) quadro %u vazio", e.info().key, static_cast<u32>(pass.scene), f);
                    ++failed;
                    break;
                }
            }
            const bool expectMotion = info.temporal || info.moving || info.sweepParam >= 0;
            if (pass.scene == EffectPreviewScene::Plate && expectMotion) {
                ++animated;
                if (distinct_frames(all, frameBytes, N) < 2) {
                    // Igual à cartela sem efeito em todo quadro: o efeito não
                    // aparece nem na prévia estática (desenha fora da camada,
                    // depende de 3D/composição). Não é a ANIMAÇÃO que falhou.
                    // Sem tempo nem varredura, o único movimento é a fonte: um
                    // gerador que a ignora sai parado de verdade.
                    if (all == inertRef) inert.emplace_back(e.info().key);
                    else if (!info.temporal && info.sweepParam < 0 && !e.wants_history()) generators.emplace_back(e.info().key);
                    else still.emplace_back(e.info().key);
                }
            }
        }
    }
    for (const std::string& k : inert) std::printf("\n    sem efeito visivel na cartela (estatica tambem): %s", k.c_str());
    for (const std::string& k : generators) std::printf("\n    independe da fonte (parado de verdade): %s", k.c_str());
    for (const std::string& k : still) std::printf("\n    previa animada parada: %s", k.c_str());
    std::printf("\n    (sequencias: %u, animadas na cartela: %u, falhas: %u, paradas: %zu, inertes: %zu) ", sequences,
                animated, failed, still.size(), inert.size());
    AUREA_CHECK_EQ(failed, 0u);
    AUREA_CHECK_MSG(still.empty(), "efeito animado com todos os quadros iguais");
}

AUREA_TEST(Gpu, AnimatedPreviewMovesTheSourceForTimeEffectsAndClampsFrames) {
    AUREA_REQUIRE_GPU();
    Gpu& g = gpu();
    // "Foto" 64×64 com um degradê: a janela que passeia tem de mostrar a mudança.
    std::vector<u8> photo(64 * 64 * 4);
    for (u32 y = 0; y < 64; ++y) for (u32 x = 0; x < 64; ++x) {
        u8* p = &photo[(y * 64 + x) * 4];
        p[0] = static_cast<u8>(x * 4); p[1] = static_cast<u8>(y * 4); p[2] = 90; p[3] = 255;
    }
    g.renderer.set_effect_preview_source(photo, 64, 64);
    constexpr u32 W = 80, H = 50;
    constexpr usize frameBytes = static_cast<usize>(W) * H * 4;
    for (const char* key : {effect_keys::kEchoTrail, effect_keys::kTimeWarpRgb, effect_keys::kMotionDetect,
                            effect_keys::kPosterizeTime, effect_keys::kTimeSlice, effect_keys::kWideTime}) {
        std::vector<u8> a, b;
        EffectPreviewSequenceInfo info;
        const Status s = g.renderer.render_effect_preview_sequence(g.effects, effect_type_id(key), W, H, 16,
                                                                   EffectPreviewScene::Photo, a, &info);
        AUREA_CHECK_MSG(s.ok(), key);
        if (!s.ok()) continue;
        AUREA_CHECK(info.temporal && info.moving);
        AUREA_CHECK_EQ(a.size(), frameBytes * 16);
        // A metade "antes" (a fonte) anda entre o primeiro e o meio da sequência.
        u32 changed = 0;
        for (u32 y = 0; y < H; ++y) for (u32 x = 2; x < W / 2 - 2; ++x) {
            const usize at = (static_cast<usize>(y) * W + x) * 4;
            if (a[at] != a[8 * frameBytes + at]) ++changed;
        }
        AUREA_CHECK_MSG(changed > 100, key);
        // Determinística: a mesma sequência de novo é igual byte a byte.
        AUREA_CHECK(g.renderer.render_effect_preview_sequence(g.effects, effect_type_id(key), W, H, 16,
                                                              EffectPreviewScene::Photo, b).ok());
        AUREA_CHECK(a == b);
    }
    // Pedidos fora de 12..16 quadros são presos na faixa.
    std::vector<u8> few, many;
    EffectPreviewSequenceInfo fewInfo, manyInfo;
    AUREA_CHECK(g.renderer.render_effect_preview_sequence(g.effects, effect_type_id(effect_keys::kSaturation), W, H, 3,
                                                          EffectPreviewScene::Photo, few, &fewInfo).ok());
    AUREA_CHECK(g.renderer.render_effect_preview_sequence(g.effects, effect_type_id(effect_keys::kSaturation), W, H, 40,
                                                          EffectPreviewScene::Photo, many, &manyInfo).ok());
    AUREA_CHECK_EQ(fewInfo.frames, kEffectPreviewSequenceMinFrames);
    AUREA_CHECK_EQ(manyInfo.frames, kEffectPreviewSequenceMaxFrames);
    AUREA_CHECK_EQ(few.size(), frameBytes * kEffectPreviewSequenceMinFrames);
    // A prévia estática não mudou: o mesmo quadro de sempre, e temporal recusado.
    std::vector<u8> one;
    AUREA_CHECK(!g.renderer.render_effect_preview(g.effects, effect_type_id(effect_keys::kEchoTrail), W, H, one, true).ok());
    std::vector<u8> bad;
    AUREA_CHECK(!g.renderer.render_effect_preview_sequence(g.effects, effect_type_id(effect_keys::kSaturation), W, H, 12,
                                                           static_cast<EffectPreviewScene>(9), bad).ok());
    g.renderer.set_effect_preview_source({}, 0, 0);
}

// =============================================================================
// Efeitos temporais (Fase 7.3 §25, §26, §61)
//
// Os dois são DECLARATIVOS: quem age é o renderer, lendo os parâmetros no
// instante. Estes testes provam que eles agem de verdade e não são dois nomes
// bonitos numa lista (§21) — e provam contra uma cena que MUDA com o tempo,
// que é o único jeito de um efeito temporal mostrar alguma coisa.
// =============================================================================
namespace {

FloatImage first_diff_frame(Scene& s, const FloatImage& base, FrameIndex from, FrameIndex to) {
    // Devolve o primeiro quadro a partir de `from` que difere de `base`.
    for (i64 i = from.value; i <= to.value; ++i) {
        const FloatImage img = s.render(FrameIndex{i});
        f32 d = 0.0f;
        for (usize k = 0; k < img.px.size(); ++k) d = std::max(d, std::fabs(img.px[k] - base.px[k]));
        if (d > 0.01f) return img;
    }
    return base;
}

} // namespace

AUREA_TEST(Gpu, PosterizeTimeHoldsTheFrameAndThenLetsItGo) {
    AUREA_REQUIRE_GPU();
    Scene s(128, 72, 30.0);
    SyntheticConfig cfg;
    cfg.width = 64;
    cfg.height = 36;
    cfg.pattern = SyntheticPattern::MovingSquare;
    cfg.frameCount = 120;
    const LayerId id = s.video(cfg, 64, 36, 0.5f);

    // Sem o efeito, o quadro anda a cada quadro.
    const FloatImage plain0 = s.render(FrameIndex{0});
    const FloatImage plain2 = s.render(FrameIndex{2});
    f32 moved = 0.0f;
    for (usize k = 0; k < plain0.px.size(); ++k) moved = std::max(moved, std::fabs(plain0.px[k] - plain2.px[k]));
    AUREA_CHECK(moved > 0.01f);

    // A 10 quadros por segundo, a composição de 30 mostra o mesmo quadro em
    // 0, 1 e 2 — e um quadro novo em 3.
    EffectInstance& e = s.add_effect(id, effect_keys::kPosterizeTime);
    e.params[0].constant = ParamValue::scalar(10.0f);
    e.params[1].constant = ParamValue::boolean(true);

    const FloatImage held0 = s.render(FrameIndex{0});
    const FloatImage held2 = s.render(FrameIndex{2});
    f32 heldDiff = 0.0f;
    for (usize k = 0; k < held0.px.size(); ++k) heldDiff = std::max(heldDiff, std::fabs(held0.px[k] - held2.px[k]));
    AUREA_CHECK_MSG(heldDiff < 0.01f, "o quadro devia estar SEGURADO de 0 a 2");

    const FloatImage held3 = s.render(FrameIndex{3});
    f32 nextDiff = 0.0f;
    for (usize k = 0; k < held0.px.size(); ++k) nextDiff = std::max(nextDiff, std::fabs(held0.px[k] - held3.px[k]));
    AUREA_CHECK_MSG(nextDiff > 0.01f, "o quadro devia DESTRAVAR no 3");
}

AUREA_TEST(Gpu, TimeWarpRgbWarmsBeforeAnimatedBlendBecomesVisible) {
    // Fresh renderer: another test must not hide a missing warmup declaration.
    Gpu fresh;
    AUREA_CHECK(fresh.ok);
    if (!fresh.ok) return;
    auto project = Project::create_new(32, 32, 30, "RGB warmup");
    AUREA_CHECK(project.ok());
    if (!project.ok()) return;
    auto* comp = project->timeline().composition(project->timeline().root());
    const auto id = comp->add_layer(LayerKind::Shape, "animated RGB");
    auto* layer = comp->layer(id);
    layer->shape.bounds = Rect{0, 0, 32, 32};
    layer->shape.fillColor = Vec4{1, 0, 0, 1};
    EffectInstance effect;
    effect.id = 1;
    effect.type = fresh.effects.find_key(effect_keys::kTimeWarpRgb);
    initialize_instance(effect, *fresh.effects.params(effect.type));
    effect.params[4].constant = ParamValue::scalar(0.0f);
    layer->effects.push_back(std::move(effect));
    const auto key = PipelineKey::fullscreen(ShaderId::effects_rgb_merge_frag, SurfaceFormat::RGBA16F);
    AUREA_CHECK(!fresh.renderer.shaders().has_pipeline(key));
    RenderSettings settings;
    OffscreenTarget target{fresh.target(32, 32), 32, 32};
    FrameStats stats;
    RenderTimings timings;
    FrameSnapshot snapshot;
    fresh.renderer.prepare(*comp, *project, FrameIndex{10}, nullptr, nullptr, nullptr,
                           settings, 1, 0, DecodeMode::Still, 1, snapshot);
    AUREA_CHECK(fresh.renderer.render(snapshot, settings, &target, stats, timings).ok());
    // At zero blend no RGB merge pass runs, but later playback still needs it.
    AUREA_CHECK(fresh.renderer.shaders().has_pipeline(key));
    fresh.renderer.shaders().mark_steady_state();
    layer->effects[0].params[4].constant = ParamValue::scalar(100.0f);
    fresh.renderer.prepare(*comp, *project, FrameIndex{11}, nullptr, nullptr, nullptr,
                           settings, 2, 0, DecodeMode::Playback, 1, snapshot);
    AUREA_CHECK(fresh.renderer.render(snapshot, settings, &target, stats, timings).ok());
    AUREA_CHECK_EQ(fresh.renderer.shaders().compiles_since_mark(), 0u);
    fresh.backend.wait_idle();
}

AUREA_TEST(Gpu, TimeWarpRgbReadsEachChannelFromItsOwnInstant) {
    AUREA_REQUIRE_GPU();
    Scene s(128, 72, 30.0);
    SyntheticConfig cfg;
    cfg.width = 64;
    cfg.height = 36;
    cfg.pattern = SyntheticPattern::MovingSquare;
    cfg.frameCount = 120;
    const LayerId id = s.video(cfg, 64, 36, 0.5f);

    // Referência: o que o quadro 10 mostra, sem efeito nenhum.
    const FloatImage ref10 = s.render(FrameIndex{10});
    const FloatImage ref20 = s.render(FrameIndex{20});

    // Vermelho 10 quadros ATRÁS, verde e azul no instante.
    EffectInstance& e = s.add_effect(id, effect_keys::kTimeWarpRgb);
    e.params[0].constant = ParamValue::scalar(-10.0f);
    e.params[1].constant = ParamValue::scalar(0.0f);
    e.params[2].constant = ParamValue::scalar(0.0f);
    e.params[3].constant = ParamValue::scalar(0.0f);   // quadros = 0
    e.params[4].constant = ParamValue::scalar(100.0f);
    e.params[5].constant = ParamValue::boolean(false);

    const FloatImage warped = s.render(FrameIndex{20});

    // O vermelho do quadro 20 com o efeito tem de ser o vermelho do QUADRO 10,
    // e o verde e o azul continuam os do quadro 20.
    f32 rErr = 0.0f, gErr = 0.0f, bErr = 0.0f;
    for (u32 y = 0; y < warped.height; ++y) {
        for (u32 x = 0; x < warped.width; ++x) {
            const usize k = (static_cast<usize>(y) * warped.width + x) * 4;
            rErr = std::max(rErr, std::fabs(warped.px[k + 0] - ref10.px[k + 0]));
            gErr = std::max(gErr, std::fabs(warped.px[k + 1] - ref20.px[k + 1]));
            bErr = std::max(bErr, std::fabs(warped.px[k + 2] - ref20.px[k + 2]));
        }
    }
    // Cada canal no seu instante, no MESMO pixel: é a definição do efeito.
    AUREA_CHECK_MSG(rErr < 0.02f, "o vermelho devia vir do quadro 10");
    AUREA_CHECK_MSG(gErr < 0.02f, "o verde devia ficar no quadro 20");
    AUREA_CHECK_MSG(bErr < 0.02f, "o azul devia ficar no quadro 20");
}

// -----------------------------------------------------------------------------
// TimeSlice em vídeo (0.2.1: "TimeSlice congela o preview no iOS e Android").
// Doze faixas, de t−6 a t+6, cada uma num quadro do MESMO decoder.
//   Parado: o quadro só sai pronto com TODAS as faixas no instante certo. As
//   aproximadas saíam "prontas", o Engine não redesenhava quando a faixa
//   chegava e o play começava sem as faixas de trás.
//   Tocando: nenhuma faixa tira o decoder do playback. O pedido Still da faixa
//   de trás virava seek a cada quadro e o decoder não andava (prévia parada).
//   Densidade (AUTO, refino parado): a faixa guardada é reamostrada; refazer
//   pelo decoder fazia o refino e o render seguinte se desfazerem sem fim.
// -----------------------------------------------------------------------------
namespace {
struct SliceFrame { FloatImage img; bool incomplete = true; bool exactVideo = false; };

/// Um prepare + render como a prévia: parado o Engine também pede Playback
/// (o buffer do decoder), tocando idem — só `previewPlaying` muda.
SliceFrame time_slice_frame(Scene& s, FrameIndex t, bool playing, bool finalQuality = false, u32 den = 1) {
    Gpu& g = gpu();
    static u64 frame = 700000;
    RenderSettings rs;
    rs.previewDenominator = den;
    rs.dither = false;
    rs.gpuTimers = false;
    rs.finalQuality = finalQuality;
    rs.previewPlaying = playing;
    FrameSnapshot snap;
    (void)g.renderer.take_incomplete();
    g.renderer.prepare(*s.comp, s.project, t, &s.media, &Scene::lookup, &s, rs, ++frame, 1,
                       DecodeMode::Playback, 1.0f, snap);
    SliceFrame out;
    out.exactVideo = snap.missingVideoFrames == 0 && snap.staleVideoFrames == 0;
    const u32 w = std::max(1u, s.comp->width() / den), h = std::max(1u, s.comp->height() / den);
    OffscreenTarget off{g.target(w, h), w, h};
    FrameStats stats;
    RenderTimings timings;
    const Status rendered = g.renderer.render(snap, rs, &off, stats, timings);
    AUREA_CHECK_MSG(rendered.ok(), "render do TimeSlice falhou");
    out.incomplete = g.renderer.take_incomplete() || !rendered.ok();
    g.backend.wait_idle();
    std::vector<u16> half(static_cast<usize>(w) * h * 4);
    AUREA_CHECK(g.backend.read_texture(off.texture, half.data(), w * 8).ok());
    out.img.width = w;
    out.img.height = h;
    out.img.px.resize(half.size());
    for (usize i = 0; i < half.size(); ++i) out.img.px[i] = half_to_float(half[i]);
    return out;
}

/// Vídeo 96×24 em cinza por quadro (o nível diz QUAL quadro), GOP de 30, com
/// TimeSlice de 12 faixas lado a lado em x.
LayerId time_slice_scene(Scene& s, u32 decodeCostUs = 0) {
    SyntheticConfig cfg;
    cfg.width = 96;
    cfg.height = 24;
    cfg.frameCount = 120;
    cfg.gop = 30;
    cfg.decodeCostUs = decodeCostUs;
    cfg.pattern = SyntheticPattern::FrameGray;
    const LayerId id = s.video(cfg, 48.0f, 12.0f);
    EffectInstance& e = s.add_effect(id, effect_keys::kTimeSlice);
    e.params[0].constant = ParamValue::scalar(0.0f);    // direção: faixas ao longo de x
    e.params[1].constant = ParamValue::scalar(12.0f);   // faixas
    return id;
}

/// Parado em `t` até o renderer dizer pronto (vídeo exato, nada incompleto).
bool time_slice_settle(Scene& s, FrameIndex t, SliceFrame& out, bool finalQuality = false, u32 den = 1) {
    for (int i = 0; i < 600; ++i) {
        out = time_slice_frame(s, t, false, finalQuality, den);
        if (out.exactVideo && !out.incomplete) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    return false;
}
} // namespace

AUREA_TEST(Gpu, TimeSlicePausedPreviewWaitsForEveryExactSlice) {
    AUREA_REQUIRE_GPU();
    Scene s(96, 24, 30.0);
    (void)time_slice_scene(s);
    const FrameIndex t{45};   // faixas de 39 a 51: a de 39 pede seek ao keyframe 30
    SliceFrame paused;
    AUREA_CHECK_MSG(time_slice_settle(s, t, paused), "a prévia parada nunca fechou as faixas");

    // Referência: o export (espera cada faixa exata), sem as faixas guardadas.
    gpu().renderer.release_project_resources();
    SliceFrame exported;
    AUREA_CHECK(time_slice_settle(s, t, exported, true));
    const f32 left = exported.img.at(1, 12)[0], right = exported.img.at(94, 12)[0];
    AUREA_CHECK_MSG(std::fabs(left - right) > 0.02f, "as pontas deviam mostrar instantes diferentes");
    // "Pronto" na prévia parada tem de ser o quadro do export, não aproximadas.
    AUREA_CHECK_EQ(paused.img.px.size(), exported.img.px.size());
    AUREA_CHECK_MSG(max_abs_diff(paused.img, exported.img) < 0.01f,
                    "parado e pronto, o TimeSlice devia ter todas as faixas exatas");
}

AUREA_TEST(Gpu, TimeSlicePlaybackNeverPullsTheDecoderBack) {
    AUREA_REQUIRE_GPU();
    Scene s(96, 24, 30.0);
    (void)time_slice_scene(s, 500);
    SliceFrame paused;
    AUREA_CHECK(time_slice_settle(s, FrameIndex{40}, paused));
    SyntheticDecoder* decoder = s.factory->last.load();
    AUREA_CHECK(decoder != nullptr);
    if (!decoder) return;
    const u32 seeksBefore = decoder->seeks.load();
    u32 exactFrames = 0;
    for (i64 f = 41; f <= 80; ++f) {
        const SliceFrame playing = time_slice_frame(s, FrameIndex{f}, true);
        if (playing.exactVideo) ++exactFrames;
        std::this_thread::sleep_for(std::chrono::milliseconds(4));
    }
    const u32 seeks = decoder->seeks.load() - seeksBefore;
    if (seeks > 1) std::printf("\n    seeks tocando: %u", seeks);
    AUREA_CHECK_MSG(seeks <= 1, "tocando, faixa nenhuma pode levar o decoder para trás (seek a cada quadro)");
    AUREA_CHECK_MSG(exactFrames >= 30, "tocando, o quadro do playhead devia chegar exato");
}

AUREA_TEST(Gpu, TimeSliceDensityChangeResamplesStoredSlices) {
    AUREA_REQUIRE_GPU();
    Scene s(96, 24, 30.0);
    (void)time_slice_scene(s);
    const FrameIndex t{45};
    SliceFrame half;
    AUREA_CHECK(time_slice_settle(s, t, half, false, 2));
    // Refino parado (densidade inteira) e o render seguinte (meia, de novo):
    // as faixas guardadas servem nos dois, prontos já no primeiro render.
    const SliceFrame fine = time_slice_frame(s, t, false, false, 1);
    AUREA_CHECK_MSG(fine.exactVideo && !fine.incomplete, "o refino não pode jogar fora as faixas guardadas");
    const SliceFrame back = time_slice_frame(s, t, false, false, 2);
    AUREA_CHECK_MSG(back.exactVideo && !back.incomplete, "voltar à densidade de antes não pode refazer as faixas");
    AUREA_CHECK(max_abs_diff(back.img, half.img) < 0.01f);
    gpu().renderer.release_project_resources();
    SliceFrame exported;
    AUREA_CHECK(time_slice_settle(s, t, exported, true));
    // Cinza uniforme por faixa: a reamostrada é o mesmo instante do export.
    AUREA_CHECK(max_abs_diff(fine.img, exported.img) < 0.01f);
}

// 0.5.3 ("Timeslice cannot render export at 1080p"): os instantes de um quadro
// cabem no teto das faixas guardadas. Acima dele a faixa perde densidade (a
// GPU do aparelho não esgota) e o quadro continua com TODAS as faixas exatas.
AUREA_TEST(Gpu, TimeSliceExportFitsTheSliceBudgetByLoweringDensity) {
    AUREA_REQUIRE_GPU();
    Scene s(1920, 1080, 30.0);
    SyntheticConfig cfg;
    cfg.width = 1920;
    cfg.height = 1080;
    cfg.frameCount = 120;
    cfg.gop = 30;
    cfg.pattern = SyntheticPattern::FrameGray;
    const LayerId id = s.video(cfg, 960.0f, 540.0f);
    EffectInstance& e = s.add_effect(id, effect_keys::kTimeSlice);
    e.params[0].constant = ParamValue::scalar(0.0f);    // faixas ao longo de x
    e.params[1].constant = ParamValue::scalar(32.0f);   // o máximo
    e.params[3].constant = ParamValue::scalar(1.0f);    // interpolar: 64 amostras
    Renderer& r = gpu().renderer;
    const u64 before = r.slice_cache_budget();
    r.release_project_resources();
    r.set_slice_cache_budget(96ull << 20);   // 33 instantes de 1080p pediriam 520 MB
    r.reset_heavy_stats();
    SliceFrame exported;
    AUREA_CHECK_MSG(time_slice_settle(s, FrameIndex{45}, exported, true), "o export do TimeSlice 1080p nunca fechou as faixas");
    const HeavyStats hs = r.heavy_stats();
    std::printf("\n    faixas %ux%u, %llu MB guardados", hs.lastSliceWidth, hs.lastSliceHeight,
                static_cast<unsigned long long>(hs.sliceCacheBytes >> 20));
    AUREA_CHECK(hs.sliceCacheBytes <= (96ull << 20));
    AUREA_CHECK(hs.lastSliceWidth >= 16 && hs.lastSliceWidth < 1920);
    AUREA_CHECK_NEAR(static_cast<f64>(hs.lastSliceWidth) / hs.lastSliceHeight, 16.0 / 9.0, 0.05);
    const f32 left = exported.img.at(8, 540)[0], right = exported.img.at(1910, 540)[0];
    AUREA_CHECK_MSG(std::fabs(left - right) > 0.02f, "com densidade menor, as pontas ainda são instantes diferentes");
    r.release_project_resources();
    r.set_slice_cache_budget(before);
}

// -----------------------------------------------------------------------------
// Tempo amplo (CC Wide Time, 0.3.0): a média de pesos iguais dos quadros de
// t − trás a t + frente. No vídeo, cada amostra é o quadro DAQUELE instante
// (o Eco repetia o quadro de agora); na camada que anda, com "Incluir
// movimento", cada amostra vai para a posição daquele instante.
// -----------------------------------------------------------------------------
AUREA_TEST(Gpu, WideTimeAveragesTheNeighbouringFramesOfAVideo) {
    AUREA_REQUIRE_GPU();
    Scene s(96, 24, 30.0);
    SyntheticConfig cfg;
    cfg.width = 96;
    cfg.height = 24;
    cfg.frameCount = 120;
    cfg.gop = 30;
    cfg.pattern = SyntheticPattern::FrameGray;
    const LayerId id = s.video(cfg, 48.0f, 12.0f);
    std::vector<FloatImage> refs;
    for (i64 f = 43; f <= 48; ++f) {
        SliceFrame r;
        AUREA_CHECK(time_slice_settle(s, FrameIndex{f}, r, true));
        refs.push_back(r.img);
    }
    EffectInstance& e = s.add_effect(id, effect_keys::kWideTime);
    e.params[0].constant = ParamValue::scalar(3.0f);   // frente: 46, 47, 48
    e.params[1].constant = ParamValue::scalar(2.0f);   // trás: 43, 44
    e.params[3].constant = ParamValue::boolean(false);
    SliceFrame wide;
    AUREA_CHECK_MSG(time_slice_settle(s, FrameIndex{45}, wide, true), "o Tempo amplo nunca fechou os quadros");
    f32 worst = 0.0f, moved = 0.0f;
    for (usize k = 0; k < wide.img.px.size(); k += 4) {
        f32 avg = 0.0f;
        for (const FloatImage& r : refs) avg += r.px[k] / static_cast<f32>(refs.size());
        worst = std::max(worst, std::fabs(wide.img.px[k] - avg));
        moved = std::max(moved, std::fabs(wide.img.px[k] - refs[2].px[k]));
    }
    AUREA_CHECK_MSG(worst < 0.01f, "o quadro devia ser a média dos quadros 43..48");
    AUREA_CHECK_MSG(moved > 0.005f, "a média devia diferir do quadro de agora");
    // Sem passos, o efeito some (o quadro de agora).
    e.params[0].constant = ParamValue::scalar(0.0f);
    e.params[1].constant = ParamValue::scalar(0.0f);
    SliceFrame off;
    AUREA_CHECK(time_slice_settle(s, FrameIndex{45}, off, true));
    AUREA_CHECK(max_abs_diff(off.img, refs[2]) < 0.01f);
}

AUREA_TEST(Gpu, WideTimeFollowsTheLayerMotionOnlyWhenAsked) {
    AUREA_REQUIRE_GPU();
    Scene s(200, 40, 30.0);
    const LayerId id = s.solid(10, 10, Vec4{1, 1, 1, 1}, 20, 20);
    Track& px = s.comp->layer(id)->tracks.get_or_create(TrackProperty::PositionX);
    (void)px.set(FrameIndex{0}, 20.0f);
    (void)px.set(FrameIndex{10}, 220.0f);   // 20 px por quadro
    EffectInstance& e = s.add_effect(id, effect_keys::kWideTime);
    e.params[0].constant = ParamValue::scalar(1.0f);
    e.params[1].constant = ParamValue::scalar(1.0f);
    const FloatImage img = s.render(FrameIndex{4}, 1, true);   // 100 agora, 80 antes, 120 depois
    const f32 before = img.at(80, 20)[0], now = img.at(100, 20)[0], after = img.at(120, 20)[0];
    AUREA_CHECK_MSG(std::fabs(before - 1.0f / 3.0f) < 0.03f, "a cópia de trás devia ter 1/3");
    AUREA_CHECK_MSG(std::fabs(now - 1.0f / 3.0f) < 0.03f, "a de agora devia ter 1/3");
    AUREA_CHECK_MSG(std::fabs(after - 1.0f / 3.0f) < 0.03f, "a da frente devia ter 1/3");
    // Desligado (como no AE): a forma não muda no tempo — nada a somar.
    e.params[3].constant = ParamValue::boolean(false);
    const FloatImage still = s.render(FrameIndex{4}, 1, true);
    AUREA_CHECK(still.at(80, 20)[0] < 0.01f);
    AUREA_CHECK(still.at(100, 20)[0] > 0.97f);
}

#include "TemporalMemoryGpu.inl"

// -----------------------------------------------------------------------------
// Detectar movimento: a diferença entre o quadro e a MESMA fonte N quadros
// antes. Referência calculada dos próprios quadros sem efeito (mesma
// decodificação), na conta do shader: |agora − antes| em valores de tela.
// -----------------------------------------------------------------------------
namespace {
struct MotionRef { f32 worst = 0.0f; f32 brightMoved = 0.0f; f32 brightStill = 0.0f; };
MotionRef compare_motion(const FloatImage& got, const FloatImage& now, const FloatImage& before, int mode, f32 gain) {
    MotionRef r;
    for (u32 y = 0; y < got.height; ++y) {
        for (u32 x = 0; x < got.width; ++x) {
            f32 moved = 0.0f;
            for (int c = 0; c < 3; ++c) {
                const f32 d = srgb_encode(std::clamp(now.at(x, y)[c], 0.0f, 1.0f)) - srgb_encode(std::clamp(before.at(x, y)[c], 0.0f, 1.0f));
                const f32 m = mode == 1 ? std::fmax(d, 0.0f) : mode == 2 ? std::fmax(-d, 0.0f) : std::fabs(d);
                const f32 want = srgb_decode(std::clamp(m * gain, 0.0f, 1.0f));
                r.worst = std::fmax(r.worst, std::fabs(got.at(x, y)[c] - want));
                moved = std::fmax(moved, std::fabs(d));
            }
            const f32 v = std::fmax(got.at(x, y)[0], std::fmax(got.at(x, y)[1], got.at(x, y)[2]));
            if (moved > 0.2f) r.brightMoved = std::fmax(r.brightMoved, v);
            if (moved < 0.002f) r.brightStill = std::fmax(r.brightStill, v);
        }
    }
    return r;
}
} // namespace

AUREA_TEST(Gpu, MotionDetectShowsOnlyWhatMovedSinceTheDelayedFrame) {
    AUREA_REQUIRE_GPU();
    Scene s(96, 72, 30.0);
    SyntheticConfig cfg;
    cfg.width = 96;
    cfg.height = 72;
    cfg.pattern = SyntheticPattern::MovingSquare;   // quadrado xadrez andando 1 px/quadro sobre degradê parado
    cfg.frameCount = 120;
    const LayerId id = s.video(cfg, 48, 36);
    const FloatImage f20 = s.render(FrameIndex{20});
    const FloatImage f19 = s.render(FrameIndex{19});
    const FloatImage f15 = s.render(FrameIndex{15});

    EffectInstance& e = s.add_effect(id, effect_keys::kMotionDetect);
    e.params[0].constant = ParamValue::scalar(5.0f);    // 5 quadros atrás
    const FloatImage all5 = s.render(FrameIndex{20});
    const MotionRef r5 = compare_motion(all5, f20, f15, 0, 1.0f);
    std::printf("    detectar movimento (5 quadros): erro %.4f, movido %.3f, parado %.4f\n", r5.worst, r5.brightMoved, r5.brightStill);
    AUREA_CHECK_MSG(r5.worst < 0.03f, "a diferenca devia ser a do quadro 15");
    AUREA_CHECK_MSG(r5.brightMoved > 0.3f, "onde o quadrado andou devia acender");
    AUREA_CHECK_MSG(r5.brightStill < 0.01f, "o fundo parado devia ficar preto");

    // Atraso de 1: a comparação é com o quadro 19, não com o 15.
    e.params[0].constant = ParamValue::scalar(1.0f);
    const FloatImage all1 = s.render(FrameIndex{20});
    AUREA_CHECK_MSG(compare_motion(all1, f20, f19, 0, 1.0f).worst < 0.03f, "atraso 1 devia comparar com o quadro 19");
    AUREA_CHECK_MSG(compare_motion(all1, f20, f15, 0, 1.0f).worst > 0.1f, "atraso 1 nao pode ser o quadro 15");

    // Só o que CLAREOU / só o que ESCURECEU, com brilho 2.
    e.params[0].constant = ParamValue::scalar(5.0f);
    e.params[1].constant = ParamValue::scalar(2.0f);
    e.params[4].constant = ParamValue::scalar(1.0f);
    const FloatImage brighter = s.render(FrameIndex{20});
    AUREA_CHECK_MSG(compare_motion(brighter, f20, f15, 1, 2.0f).worst < 0.03f, "mais claro: so onde clareou");
    e.params[4].constant = ParamValue::scalar(2.0f);
    const FloatImage darker = s.render(FrameIndex{20});
    AUREA_CHECK_MSG(compare_motion(darker, f20, f15, 2, 2.0f).worst < 0.03f, "mais escuro: so onde escureceu");
    f32 overlap = 0.0f;   // nenhum pixel acende nos dois modos
    for (usize k = 0; k < brighter.px.size(); k += 4)
        overlap = std::fmax(overlap, std::fmin(brighter.px[k] + brighter.px[k + 1] + brighter.px[k + 2], darker.px[k] + darker.px[k + 1] + darker.px[k + 2]));
    AUREA_CHECK_MSG(overlap < 0.01f, "clareou e escureceu no mesmo pixel");

    // Saturação 0 = cinza; mistura 0 = o quadro original; e o export (qualidade
    // final) espera o quadro de trás e dá o mesmo resultado do preview.
    e.params[4].constant = ParamValue::scalar(0.0f);
    e.params[1].constant = ParamValue::scalar(1.0f);
    const FloatImage exported = s.render(FrameIndex{20}, 1, true);
    AUREA_CHECK_MSG(compare_motion(exported, f20, f15, 0, 1.0f).worst < 0.03f, "o export devia ver o mesmo movimento");
    e.params[5].constant = ParamValue::scalar(0.0f);
    const FloatImage untouched = s.render(FrameIndex{20});
    f32 diff = 0.0f;
    for (usize k = 0; k < untouched.px.size(); ++k) diff = std::fmax(diff, std::fabs(untouched.px[k] - f20.px[k]));
    AUREA_CHECK_MSG(diff < 0.01f, "mistura 0 devia ser o quadro original");
}

// -----------------------------------------------------------------------------
// Datamosh: o quadro de referência (a fonte presa por "Quadros segurados")
// arrastado pelos vetores por bloco. Determinístico (o mesmo quadro dá a mesma
// imagem, no preview e no export), e visível também numa imagem parada.
// Com AUREA_DATAMOSH_PNG=<pasta>, grava os quadros para olhar.
// -----------------------------------------------------------------------------
namespace {
f32 max_diff(const FloatImage& a, const FloatImage& b) {
    f32 d = 0.0f;
    for (usize k = 0; k < a.px.size() && k < b.px.size(); ++k) d = std::fmax(d, std::fabs(a.px[k] - b.px[k]));
    return d;
}
f32 mean_diff(const FloatImage& a, const FloatImage& b) {
    f64 d = 0.0;
    const usize n = std::min(a.px.size(), b.px.size());
    for (usize k = 0; k < n; ++k) d += std::fabs(a.px[k] - b.px[k]);
    return n ? static_cast<f32>(d / static_cast<f64>(n)) : 0.0f;
}
void dump_mosh(const char* tag, const FloatImage& img) {
    const char* dir = std::getenv("AUREA_DATAMOSH_PNG");
    if (dir && *dir) (void)write_png(std::string(dir) + "/datamosh_" + tag + ".png", img.encoded());
}
} // namespace

AUREA_TEST(Gpu, DatamoshDragsTheHeldFrameAndIsDeterministic) {
    AUREA_REQUIRE_GPU();
    Scene s(96, 72, 30.0);
    SyntheticConfig cfg;
    cfg.width = 96;
    cfg.height = 72;
    cfg.pattern = SyntheticPattern::FastSquare;   // quadrado xadrez andando 8 px/quadro (volta a cada 7)
    cfg.frameCount = 120;
    const LayerId id = s.video(cfg, 48, 36);
    const FloatImage plain16 = s.render(FrameIndex{16});
    const FloatImage plain18 = s.render(FrameIndex{18});
    dump_mosh("video_original_18", plain18);

    EffectInstance& e = s.add_effect(id, effect_keys::kDatamosh);
    e.params[1].constant = ParamValue::scalar(8.0f);    // blocos de 8 px
    e.params[2].constant = ParamValue::scalar(8.0f);    // referência presa por 8 quadros
    e.params[3].constant = ParamValue::scalar(1.0f);    // arraste 1 = o vetor do codec
    e.params[4].constant = ParamValue::scalar(0.0f);    // sem corrupção
    e.params[5].constant = ParamValue::scalar(0.0f);    // sem sangria
    const FloatImage a18 = s.render(FrameIndex{18});
    const FloatImage b18 = s.render(FrameIndex{18});
    dump_mosh("video_18", a18);
    AUREA_CHECK_MSG(max_diff(a18, b18) < 1e-4f, "o mesmo quadro devia dar a mesma imagem");
    // Quadro 18: fase 2 de 8, a referência é o quadro 15 (o quadrado andou 24 px,
    // além da busca de ±2 blocos). Quadro 16: fase 0, a referência acabou de
    // renovar (o quadro 15, 8 px atrás). (O FastSquare volta a cada 7 quadros:
    // 16 e 23 são a mesma imagem.)
    const FloatImage a16 = s.render(FrameIndex{16});
    dump_mosh("video_16", a16);
    const f32 err18 = mean_diff(a18, plain18), err16 = mean_diff(a16, plain16);
    std::printf("    datamosh: desvio do quadro limpo %.4f (fase 2) vs %.4f (fase 0)\n", err18, err16);
    AUREA_CHECK_MSG(err18 > 0.002f, "o datamosh devia mudar o quadro");
    AUREA_CHECK_MSG(err18 > err16, "longe da renovacao o quadro devia estar mais quebrado");
    // Arraste > 1 exagera o vetor (bloom): o quadro muda.
    e.params[3].constant = ParamValue::scalar(2.0f);
    const FloatImage bloom = s.render(FrameIndex{16});
    dump_mosh("video_16_arraste2", bloom);
    AUREA_CHECK_MSG(mean_diff(bloom, a16) > 0.001f, "o arraste devia exagerar o movimento");
    e.params[3].constant = ParamValue::scalar(1.0f);

    // O export (qualidade final) espera a referência e dá o mesmo quadro.
    const FloatImage exported = s.render(FrameIndex{18}, 1, true);
    AUREA_CHECK_MSG(max_diff(exported, a18) < 0.02f, "o export devia ver o mesmo datamosh");

    // Corrupção e sangria de cor mudam o quadro; intensidade 0 devolve o original.
    e.params[4].constant = ParamValue::scalar(100.0f);
    e.params[5].constant = ParamValue::scalar(100.0f);
    const FloatImage wild = s.render(FrameIndex{18});
    dump_mosh("video_18_corrompido", wild);
    AUREA_CHECK_MSG(mean_diff(wild, a18) > 0.002f, "corrupcao e sangria deviam aparecer");
    e.params[0].constant = ParamValue::scalar(0.0f);
    AUREA_CHECK_MSG(max_diff(s.render(FrameIndex{18}), plain18) < 0.01f, "intensidade 0 devia ser o quadro original");
}

AUREA_TEST(Gpu, DatamoshMeltsAStillImageToo) {
    AUREA_REQUIRE_GPU();
    Scene s(96, 96);
    const LayerId id = s.image(reference_image(96, 96), 48, 48);
    const FloatImage plain = s.render();
    dump_mosh("foto_original", plain);
    EffectInstance& e = s.add_effect(id, effect_keys::kDatamosh);
    e.params[4].constant = ParamValue::scalar(0.0f);   // só o arraste
    const FloatImage f0 = s.render(FrameIndex{0});
    const FloatImage f0b = s.render(FrameIndex{0});
    const FloatImage f9 = s.render(FrameIndex{9});
    dump_mosh("foto_0", f0);
    dump_mosh("foto_9", f9);
    u32 changed = 0;
    for (usize k = 0; k < f9.px.size(); ++k) changed += std::fabs(f9.px[k] - plain.px[k]) > 0.004f ? 1u : 0u;
    std::printf("    datamosh na foto: %.1f%% dos canais mudaram\n", 100.0 * changed / static_cast<f64>(f9.px.size()));
    AUREA_CHECK_MSG(changed > f9.px.size() / 10, "sem passado o datamosh devia derreter a imagem pelo ruido");
    AUREA_CHECK_MSG(max_diff(f0, f0b) < 1e-4f, "imagem parada: o mesmo quadro devia dar a mesma imagem");
    // O arraste cresce ao longo dos quadros segurados (padrão 12).
    AUREA_CHECK_MSG(mean_diff(f9, plain) > mean_diff(f0, plain), "o arraste devia crescer com os quadros segurados");
    e.params[4].constant = ParamValue::scalar(100.0f);
    const FloatImage corrupt = s.render(FrameIndex{9});
    dump_mosh("foto_9_corrompida", corrupt);
    AUREA_CHECK_MSG(mean_diff(corrupt, f9) > 0.002f, "corrupcao devia aparecer na imagem parada");
}

// =============================================================================
// O catálogo INTEIRO: todo efeito monta, compila e desenha
//
// O catálogo não pode listar efeito que fecha o app. Este teste percorre o
// registro inteiro pelo MESMO caminho do botão "aplicar": pré-aquece os
// pipelines (como o renderer faz ao abrir o projeto), adiciona o efeito numa
// camada de verdade e desenha um quadro com a validação Vulkan ligada.
//
// Shader que não compila, uniform do tamanho errado, textura faltando ou um
// índice fora do lugar aparecem AQUI — com o nome do efeito — em vez de na mão
// de quem está editando. Os valores são os de demonstração (§13), porque o
// padrão de fábrica é neutro em quase tudo e um efeito neutro sai da cadeia
// sem passar pelo shader: o teste não provaria nada.
// =============================================================================
AUREA_TEST(Gpu, EveryRegisteredEffectBuildsAndRenders) {
    AUREA_REQUIRE_GPU();

    const u32 total = gpu().effects.count();
    AUREA_CHECK_MSG(total > 0, "o registro de efeitos está vazio");

    // Pré-aquecimento: é o que o Renderer faz na inicialização com os pipelines
    // de TODOS os efeitos. Se um shader do catálogo não compilar, o erro sai
    // daqui — antes de qualquer projeto abrir.
    {
        std::vector<PipelineKey> keys;
        gpu().effects.collect_pipelines(keys, SurfaceFormat::RGBA16F);
        AUREA_CHECK_MSG(!keys.empty(), "nenhum pipeline de efeito para pré-aquecer");
        for (const PipelineKey& k : keys) {
            AUREA_CHECK_MSG(gpu().renderer.shaders().pipeline(k).ok(),
                            "pipeline do catálogo não compilou");
        }
    }

    std::vector<std::string> broken;
    for (u32 i = 0; i < total; ++i) {
        const Effect& fx = gpu().effects.at(i);
        const char* key = fx.info().key;
        const ParameterRegistry& params = gpu().effects.params_at(i);

        Scene s(96, 96);
        // Imagem com degradê, disco claro e linhas finas: dá borda afiada para
        // o que depende de vizinhança e área clara para o que depende de luz.
        const LayerId id = s.image(reference_image(96, 96), 48, 48);
        Layer* l = s.comp->layer(id);

        EffectInstance e;
        e.id = l->alloc_effect_id();
        e.type = fx.type_id();
        initialize_instance(e, params);
        {
            std::vector<ParamValue> values(params.count());
            for (u32 p = 0; p < params.count(); ++p) values[p] = e.params[p].constant;
            if (fx.demo_values(e, values)) {
                for (u32 p = 0; p < params.count(); ++p) e.params[p].constant = values[p];
            }
        }
        l->effects.push_back(std::move(e));

        // O caminho do EDITOR: os MESMOS parâmetros, mas varridos de ponta a
        // ponta. O botão "aplicar" usa os padrões de fábrica e o usuário empurra
        // cada controle até o fim — um raio gigante, uma escala enorme. É aí que
        // mora a alocação de textura no limite do aparelho e a divisão por zero
        // que a prévia (sempre com os valores de demonstração) nunca vê.
        for (u32 p = 0; p < params.count(); ++p) {
            const ParamSpec& spec = params.at(p);
            if (spec.type != ParamType::Float && spec.type != ParamType::Int) continue;
            // E os extremos DIGITADOS (edição extrema além do slider), quando
            // a declaração alarga: o valor chega ao efeito sem ser preso.
            std::vector<f32> ends{spec.minValue, spec.maxValue};
            if (spec.hardMin < spec.minValue) ends.push_back(spec.hardMin);
            if (spec.hardMax > spec.maxValue) ends.push_back(spec.hardMax);
            for (f32 v : ends) {
                Layer* ll = s.comp->layer(id);
                ll->effects[0].params[p].constant = ParamValue::scalar(v);
                const FloatImage im = s.render();
                for (const f32 x : im.px) {
                    if (!std::isfinite(x)) {
                        broken.emplace_back(std::string(key) + ": parametro " + std::to_string(p) +
                                            " em " + std::to_string(v) + " deu pixel nao-finito");
                        break;
                    }
                }
            }
        }

        const FloatImage img = s.render();
        for (const f32 v : img.px) {
            if (!std::isfinite(v)) { broken.emplace_back(std::string(key) + ": pixel nao-finito"); break; }
        }
        if (!img.px.empty()) {
            f32 sum = 0.0f;
            for (const f32 v : img.px) sum += std::fabs(v);
            if (sum <= 0.0f) broken.emplace_back(std::string(key) + ": quadro preto");
        }
    }

    for (const std::string& b : broken) std::printf("\n    efeito quebrado: %s", b.c_str());
    AUREA_CHECK_MSG(broken.empty(), "efeito do catálogo nao desenha");
}

// 1.0.6 (frente engine): o mesmo catalogo sobre as camadas que a varredura
// acima nao cobre - 1x1 px e uma camada inteira transparente -, nos padroes
// e em cada controle numerico no minimo e no maximo do slider. O que se procura
// aqui e travamento (divisao por zero na extensao, textura de 0 px, dispatch
// vazio) e pixel nao-finito; quadro preto e esperado numa camada transparente.
AUREA_TEST(Gpu, EveryRegisteredEffectSurvivesOnePixelAndTransparentLayers) {
    AUREA_REQUIRE_GPU();
    std::vector<std::string> broken;
    const u32 total = gpu().effects.count();
    for (u32 i = 0; i < total; ++i) {
        const Effect& fx = gpu().effects.at(i);
        const char* key = fx.info().key;
        const ParameterRegistry& params = gpu().effects.params_at(i);
        for (u32 variant = 0; variant < 2; ++variant) {
            Scene s(16, 16);
            const LayerId id = variant == 0 ? s.image(uniform_image(1, 1, 200, 120, 40), 8, 8)
                                            : s.image(uniform_image(16, 16, 0, 0, 0, 0), 8, 8);
            Layer* l = s.comp->layer(id);
            EffectInstance e;
            e.id = l->alloc_effect_id();
            e.type = fx.type_id();
            initialize_instance(e, params);
            l->effects.push_back(std::move(e));
            const char* what = variant == 0 ? "camada 1x1" : "camada transparente";
            auto check = [&](const FloatImage& im, const std::string& when) {
                for (const f32 x : im.px) {
                    if (!std::isfinite(x)) {
                        broken.emplace_back(std::string(key) + " (" + what + "): pixel nao-finito " + when);
                        return;
                    }
                }
            };
            check(s.render(), "nos padroes");
            for (u32 p = 0; p < params.count(); ++p) {
                const ParamSpec& spec = params.at(p);
                if (spec.type != ParamType::Float && spec.type != ParamType::Int) continue;
                const ParamValue original = s.comp->layer(id)->effects[0].params[p].constant;
                for (const f32 v : {spec.minValue, spec.maxValue}) {
                    s.comp->layer(id)->effects[0].params[p].constant = ParamValue::scalar(v);
                    check(s.render(), "com o parametro " + std::to_string(p) + " em " + std::to_string(v));
                }
                s.comp->layer(id)->effects[0].params[p].constant = original;
            }
        }
    }
    for (const std::string& b : broken) std::printf("\n    efeito quebrado: %s", b.c_str());
    AUREA_CHECK_MSG(broken.empty(), "efeito do catalogo falha em camada 1x1 ou transparente");
}

// Fase 8A (custo por efeito): Varredura, Grão e Colorama eram PerPixel sem
// ColorOp — o EffectGraph os tirava do plano como identidade e, aplicados no
// projeto, não mudavam nada (só a prévia do catálogo, que chama o build
// direto, mostrava o efeito). Aqui cada efeito do catálogo, com os valores de
// demonstração, tem de MUDAR o quadro do projeto. Os recursos e a região
// visível também precisam existir: LUT, guia de repetição, pixels transparentes
// e um instante não neutro. Controles que exigem outro tipo de camada/contexto
// são verificados pelos testes específicos de comportamento citados abaixo.
namespace {
/// Efeitos que não desenham numa foto comum, com o motivo e quem os cobre.
const char* needs_other_context(const char* key) {
    struct Entry { const char* key; const char* why; };
    static constexpr Entry kEntries[] = {
        {"aurea.move.autobeat", "precisa das batidas da música (test_motion_extras.cpp)"},
        {"aurea.3d.replicator", "só em modelo, texto ou forma 3D"},
        {"aurea.3d.toon", "só em modelo, texto ou forma 3D"},
        {"aurea.3d.spacing", "só em texto 3D"},
        {"aurea.3d.deform", "só em modelo, texto ou forma 3D"},
        {"aurea.3d.scatter_surface", "só em modelo, texto ou forma 3D"},
        {"aurea.3d.physics", "só em modelo, texto ou forma 3D"},
        {"aurea.3d.force_field", "só em modelo, texto ou forma 3D (ForceField3DGpu)"},
        {"aurea.camera.motion", "só em câmera"},
        {"aurea.shape3d.cloud", "só em texto ou forma 3D (Cloud3DGpu)"},
        {"aurea.tool.camera_track", "ferramenta: guarda o rastreio, não desenha"},
        {"aurea.tool.tracking", "ferramenta: guarda o rastreio, não desenha"},
        {"aurea.rig.part", "papel da camada no Rig 2D, não desenha"},
        {"aurea.generate.extrude_reference", "precisa do contorno de texto, forma ou máscara (ExtrudeReferenceGpu)"},
    };
    for (const Entry& e : kEntries) if (std::strcmp(e.key, key) == 0) return e.why;
    return nullptr;
}
/// Efeitos que juntam a camada com OUTRA: sem escolher a segunda, nada muda.
bool reads_second_layer(const char* key) {
    static constexpr const char* kKeys[] = {
        "aurea.color.blend_layers", "aurea.key.set_matte", "aurea.composite.layer_blend_modes",
        "aurea.composite.math_ops_layers", "aurea.composite.z_comp_depth", "aurea.composite.edge_flash_light",
        "aurea.time.flicker_match_level", "aurea.time.flicker_match_color",
        "aurea.time.flicker_match_matte", "aurea.time.flicker_match_matte_color",
    };
    return std::any_of(std::begin(kKeys), std::end(kKeys), [&](const char* k) { return std::strcmp(k, key) == 0; });
}
/// Efeitos neutros nos padrões nesta foto de 96 px: um valor que aparece nela.
void expose_small_frame(const char* key, const ParameterRegistry& params, EffectInstance& e) {
    struct Entry { const char* key; const char* param; f32 value; };
    static constexpr Entry kEntries[] = {
        {"aurea.transition.circular_aperture", "completion", 50.0f},   // começa em 0 (camada inteira)
        {"aurea.light.spot_light", "light1_z", 40.0f},                 // a 480 px o cone cobre o quadro com luz 1
        {"aurea.blur.deband_diffuse", "edge_threshold", 4.0f},         // o degradê anda 2,7 níveis por px: com 2 tudo é borda
        {"aurea.blur.deband_diffuse", "diffuse_threshold", 8.0f},      // e o vizinho a 1 nível fica a menos de 1 px
        {"aurea.key.set_matte", "channel", 0.0f},                      // vermelho: o alfa da outra foto é cheio
        {"aurea.blur.sharpen_detail_bands", "edge_threshold", 1.0f},   // a foto é só borda forte, que ele não afia
    };
    for (const Entry& entry : kEntries) {
        if (std::strcmp(entry.key, key) != 0) continue;
        const u32 p = params.find(entry.param);
        AUREA_CHECK_MSG(p < params.count(), key);
        if (p < params.count()) e.params[p].constant = ParamValue::scalar(entry.value);
    }
}
} // namespace

AUREA_TEST(Gpu, EveryCatalogEffectChangesTheProjectFrame) {
    AUREA_REQUIRE_GPU();
    std::vector<std::string> inert;
    for (u32 i = 0; i < gpu().effects.count(); ++i) {
        const Effect& fx = gpu().effects.at(i);
        const char* key = fx.info().key;
        if (fx.effect_class() == EffectClass::Temporal || std::strncmp(key, "aurea.control.", 14) == 0) continue;
        // Text 3D Layout is rejected on images. Its actual glyph geometry and
        // visible XYZ changes are covered by GpuText3DLayout, not this raster fixture.
        if (fx.type_id() == effect_type_id(effect_keys::kText3DLayout)) continue;
        // Shape 3D Layout idem (só em forma 3D): coberto por Shape3DLayout.* em test_shape3d.cpp.
        if (fx.type_id() == effect_type_id(effect_keys::kShape3DLayout)) continue;
        // Os efeitos de PARTE 3D só existem em camada 3D: cobertos em test_shape3d.cpp.
        if (fx.type_id() == effect_type_id(effect_keys::kPart3DTransform) || fx.type_id() == effect_type_id(effect_keys::kPart3DHide)
            || fx.type_id() == effect_type_id(effect_keys::kPart3DTexture)) continue;
        // Text Transform / Text Animator só existem em camada de texto (o motor recusa
        // pô-los numa foto); o efeito deles no quadro é coberto por TextTransform.* e
        // TextAnimatorEditing.* / Regression2135Gpu.
        if (fx.type_id() == effect_type_id(text::kTransformEffect) || fx.type_id() == effect_type_id(text::kAnimatorEffect)) continue;
        // Grid Builder/Item are membership/controller metadata, deliberately
        // absent from Engine::query_effect_catalog. A lone photo has no grid.
        // Gpu.NewToolsGridVisibleAndMorphChangesFrame exercises actual members.
        if (std::strcmp(key, "aurea.layout.grid_builder") == 0 || std::strcmp(key, "aurea.layout.grid_item") == 0) continue;
        // Scene flare only exists on a 3D light; an image has no sceneFlare
        // placement. Regression2135Gpu.SceneFlareFollowsParentCameraAndCullsBehindLens
        // verifies visible light, parenting, camera, save/reopen and culling.
        if (fx.type_id() == effect_type_id(effect_keys::kSceneFlare)) continue;
        // A mask-less photo is not a completed AI segmentation. The dedicated
        // Gpu.NewToolsRotobrushRealMaskAndControls test loads the real model,
        // waits for final-quality inference and checks mask/inversion/mix pixels.
        if (fx.type_id() == effect_type_id(effect_keys::kRotobrush)) continue;
        // Remover fundo: o mesmo modelo; BgRemoveGpu.* confere recorte, controles e export.
        if (fx.type_id() == effect_type_id(effect_keys::kBackgroundRemove)) continue;
        // Os que chegaram depois desta lista e só agem noutro tipo de camada ou contexto.
        if (needs_other_context(key)) continue;
        const bool parenting = fx.type_id() == effect_type_id(effect_keys::kParentingHelper);
        const bool shadow = fx.type_id() == effect_type_id(effect_keys::kShadowStudio3);
        const bool cubeLut = fx.type_id() == effect_type_id(effect_keys::kCubeLut);
        const bool repeat = std::strncmp(key, "aurea.repeat.", 13) == 0;
        // Repeat/Move Along Path: o caminho é a camada logo abaixo.
        const bool repeatPath = std::strcmp(key, "aurea.repeat.path") == 0 || std::strcmp(key, "aurea.move.path") == 0;
        const bool solidMatte = std::strcmp(key, "aurea.key.solid_matte") == 0;
        // AE 2026: Remover fosco de cor só mexe em borda SEMITRANSPARENTE; Mesclar
        // precisa de outra camada (escondida, só serve de entrada).
        // Os que compõem a camada POR CIMA da outra só mostram a de baixo onde ela não é opaca.
        const bool blendLayer = reads_second_layer(key);
        const bool halfAlpha = std::strcmp(key, "aurea.color.remove_color_matting") == 0
                            || (blendLayer && std::strncmp(key, "aurea.composite.", 16) == 0);
        const bool timedMotion = std::strcmp(key, "aurea.motion.blink") == 0 || std::strcmp(key, "aurea.motion.swing_range") == 0;
        const FrameIndex sampleFrame{timedMotion ? 11 : 0};
        // Sombra projetada e Borda desenham FORA da caixa da camada: com a
        // imagem cobrindo o quadro inteiro não sobra lugar para elas — a foto
        // fica menor e o fundo claro, como no Shadow Studio.
        const bool outside = shadow ||
                             fx.type_id() == effect_type_id(effect_keys::kDropShadow) ||
                             std::strcmp(key, "aurea.stylize.drop_shadow_reference") == 0 ||
                             fx.type_id() == effect_type_id(effect_keys::kBorder) ||
                             std::strcmp(key, "aurea.stylize.long_shadow") == 0 ||   // 0.4.6: sombra longa também
                             std::strcmp(key, "aurea.stylize.radial_shadow") == 0 ||   // AE 2026: sombra radial
                             std::strcmp(key, "aurea.stylize.radial_shadow_reference") == 0 ||
                             std::strcmp(key, "aurea.light.drop_shadow") == 0;
        const ParameterRegistry& params = gpu().effects.params_at(i);
        Scene s(96, 96);
        // Black shadows need exposed, lit background; a full opaque image
        // covering a black canvas cannot reveal them.
        if (outside) s.comp->set_background(Color{1, 1, 1, 1});
        const u32 size = repeat ? 12u : outside || parenting ? 40u : 96u;
        if (repeatPath) s.solid(60, 60, {0, 0, 0, 1}, 48, 48);
        auto pixels = reference_image(size, size);
        if (halfAlpha) {
            for (u32 y = 0; y < size / 2; ++y) for (u32 x = 0; x < size; ++x)
                pixels.rgba[(static_cast<usize>(y) * size + x) * 4 + 3] = 128;
        }
        if (solidMatte) {
            for (u32 y = 0; y < size / 2; ++y) for (u32 x = 0; x < size / 2; ++x)
                pixels.rgba[(static_cast<usize>(y) * size + x) * 4 + 3] = 0;
        }
        const LayerId id = s.image(std::move(pixels), 48, 48);
        if (fx.type_id() == effect_type_id(effect_keys::kRasterExtrude) || fx.type_id() == effect_type_id(effect_keys::kDepthRelief)) {
            // EffectAdd enables 3D in production. Direct fixture insertion
            // must also expose a side face for depth to affect the picture.
            s.comp->layer(id)->threeD = true;
            s.comp->layer(id)->transform.rotation.y = 30.f;
        }
        if (parenting) {
            const LayerId parent = s.comp->add_layer(LayerKind::Null, "rotated parent");
            s.comp->layer(parent)->transform.position = {48, 48, 0};
            s.comp->layer(parent)->transform.rotation.z = 35;
            s.comp->layer(id)->parent = parent;
            s.comp->layer(id)->transform.position = {0, 0, 0};
        }
        const FloatImage plain = s.render(sampleFrame);
        std::shared_ptr<CubeLut> cube;
        if (cubeLut) {
            cube = std::make_shared<CubeLut>(); cube->size = 2; cube->dimensions = 3;
            for (int b = 0; b < 2; ++b) for (int g = 0; g < 2; ++g) for (int r = 0; r < 2; ++r)
                cube->values.push_back({static_cast<f32>(b), static_cast<f32>(g), static_cast<f32>(r), 1});
            gpu().renderer.set_cube_lookup([](void* data, AssetId) -> std::shared_ptr<const CubeLut> {
                return *static_cast<std::shared_ptr<CubeLut>*>(data);
            }, &cube);
        }
        EffectInstance e;
        e.id = s.comp->layer(id)->alloc_effect_id();
        e.type = fx.type_id();
        initialize_instance(e, params);
        std::vector<ParamValue> values(params.count());
        for (u32 p = 0; p < params.count(); ++p) values[p] = e.params[p].constant;
        if (fx.demo_values(e, values)) {
            for (u32 p = 0; p < params.count(); ++p) e.params[p].constant = values[p];
        }
        if (parenting) e.params[0].constant = ParamValue::scalar(0.f);
        // Corner Pin intentionally starts at identity; move one corner.
        if (fx.type_id() == effect_type_id(effect_keys::kCornerPin))
            e.params[0].constant = ParamValue::scalar(20.f);
        if (cubeLut) e.params[0].constant.ref = AssetId{12, 1}.pack();
        if (repeat) {
            e.params[0].constant = ParamValue::scalar(4);
            e.params[1].constant = ParamValue::vec2(22, 22);
            e.params[5].constant = ParamValue::scalar(2);
            e.params[6].constant = ParamValue::scalar(26);
        }
        if (solidMatte) e.params[0].constant = ParamValue::color(0, 0, 1, 1);
        expose_small_frame(key, params, e);
        if (std::strcmp(key, "aurea.transform.offset") == 0) e.params[0].constant = ParamValue::vec2(17, 11);
        // Traço no caminho segue a máscara da camada: sem caminho não desenha nada.
        if (std::strcmp(key, "aurea.generate.path_stroke") == 0) {
            Mask m;
            m.operation = MaskOperation::None;
            for (Vec2 p : {Vec2{20, 20}, Vec2{76, 20}, Vec2{76, 76}, Vec2{20, 76}}) m.points.push_back({p, {}, {}});
            s.comp->layer(id)->masks.push_back(std::move(m));
        }
        // AE reference batch C: Smear moves the source mask inside the boundary mask.
        if (std::strcmp(key, "aurea.distort.smear_mask_reference") == 0) {
            auto addMask = [&](f32 x0, f32 y0, f32 x1, f32 y1) {
                Mask m;
                m.id = static_cast<u32>(s.comp->layer(id)->masks.size());
                m.operation = MaskOperation::None;
                for (Vec2 p : {Vec2{x0, y0}, Vec2{x1, y0}, Vec2{x1, y1}, Vec2{x0, y1}}) m.points.push_back({p, {}, {}});
                s.comp->layer(id)->masks.push_back(std::move(m));
            };
            addMask(32, 32, 56, 56);
            addMask(8, 8, 88, 88);
            e.params[0].constant = ParamValue::scalar(1);
            e.params[1].constant = ParamValue::scalar(2);
        }
        if (blendLayer) {
            const LayerId other = s.image(quadrants(size, size), 48, 48);
            s.comp->layer(other)->visible = false;
            s.comp->reorder_layer(id, s.comp->order().size() - 1);
            for (u32 slot = 0; slot < fx.input_layer_count(); ++slot) {
                const i32 p = fx.input_layer_param_at(slot);
                if (p < 0 || static_cast<u32>(p) >= params.count()) continue;
                e.params[p].constant.ref = other.pack();
                e.params[p].constant.v[0] = static_cast<f32>(other.index);
            }
        }
        s.comp->layer(id)->effects.push_back(std::move(e));
        // A prévia da IA local é assíncrona (não trava o render); a qualidade
        // final espera o mapa, como a exportação.
        const bool localAi = std::strncmp(key, "aurea.ai.", 9) == 0;
        const FloatImage with = s.render(sampleFrame, 1, localAi);
        if (cubeLut) gpu().renderer.set_cube_lookup(nullptr, nullptr);
        u32 changed = 0;
        for (usize k = 0; k < with.px.size() && k < plain.px.size(); ++k) changed += std::fabs(with.px[k] - plain.px[k]) > 0.004f ? 1u : 0u;
        if (std::strncmp(key, "aurea.audio.", 12) == 0) {
            // Audio sends must leave video untouched; Audio tests validate PCM.
            AUREA_CHECK_EQ(changed, 0u);
        } else if (changed == 0 && std::strncmp(key, "aurea.text.", 11) != 0) {
            // 0.5.0: os efeitos de texto antigos só existem para abrir projetos; viram animadores (migrate_text_effects).
            inert.emplace_back(key);
        }
    }
    for (const std::string& k : inert) std::printf("\n    efeito sem efeito no projeto: %s", k.c_str());
    AUREA_CHECK_MSG(inert.empty(), "efeito do catalogo aplicado nao muda o quadro");
}

// A foto do app como base das prévias: o efeito é mostrado sobre ela.
AUREA_TEST(Gpu, EffectPreviewComparisonPreservesTheOriginalHalf) {
    AUREA_REQUIRE_GPU();
    Gpu& g = gpu();
    constexpr u32 w = 160, h = 100;
    std::vector<u8> photo(w * h * 4);
    for (u32 y = 0; y < h; ++y) for (u32 x = 0; x < w; ++x) {
        u8* p = &photo[(y * w + x) * 4];
        p[0] = 180; p[1] = 60; p[2] = 20; p[3] = 255;
    }
    g.renderer.set_effect_preview_source(photo, w, h);
    std::vector<u8> raw, comparison;
    const auto id = effect_type_id(effect_keys::kSaturation);
    AUREA_CHECK(g.renderer.render_effect_preview(g.effects, id, w, h, raw).ok());
    AUREA_CHECK(g.renderer.render_effect_preview(g.effects, id, w, h, comparison, true).ok());
    AUREA_CHECK_EQ(comparison.size(), photo.size());
    usize originalErrors = 0, effectErrors = 0, changed = 0, transparent = 0;
    for (u32 y = 0; y < h; ++y) for (u32 x = 0; x < w; ++x) {
        const usize i = (y * w + x) * 4;
        if (comparison[i + 3] != 255) ++transparent;
        for (u32 c = 0; c < 3; ++c) {
            if (x < w / 2 - 2 && std::abs(int(comparison[i+c]) - int(photo[i+c])) > 1) ++originalErrors;
            if (x > w / 2 + 2 && std::abs(int(comparison[i+c]) - int(raw[i+c])) > 1) ++effectErrors;
            if (x > w / 2 + 2 && std::abs(int(comparison[i+c]) - int(photo[i+c])) > 10) ++changed;
        }
    }
    AUREA_CHECK_EQ(originalErrors, 0u);
    AUREA_CHECK_EQ(effectErrors, 0u);
    AUREA_CHECK_EQ(transparent, 0u);
    AUREA_CHECK(changed > 1000);
    g.renderer.set_effect_preview_source({}, 0, 0);
}

AUREA_TEST(Gpu, EffectPreviewUsesThePhotoWhenGiven) {
    AUREA_REQUIRE_GPU();
    Gpu& g = gpu();
    // "Foto" 64×64: metade de cima vermelha, metade de baixo azul.
    std::vector<u8> photo(64 * 64 * 4);
    for (u32 y = 0; y < 64; ++y) for (u32 x = 0; x < 64; ++x) {
        u8* p = &photo[(y * 64 + x) * 4];
        p[0] = y < 32 ? 220 : 20; p[1] = 30; p[2] = y < 32 ? 20 : 220; p[3] = 255;
    }
    g.renderer.set_effect_preview_source(photo, 64, 64);
    std::vector<u8> rgba;
    AUREA_CHECK(g.renderer.render_effect_preview(g.effects, effect_type_id(effect_keys::kSaturation), 160, 100, rgba).ok());
    // Card 1,6:1 recorta em cima/embaixo com o corte puxado para cima: o topo
    // do card é a parte vermelha e o pé é a azul.
    const u8* top = &rgba[(5 * 160 + 80) * 4];
    const u8* bottom = &rgba[(95 * 160 + 80) * 4];
    std::printf("    previa com foto: topo (%u,%u,%u) pe (%u,%u,%u)\n", top[0], top[1], top[2], bottom[0], bottom[1], bottom[2]);
    AUREA_CHECK(top[0] > top[2]);
    AUREA_CHECK(bottom[2] > bottom[0]);
    g.renderer.set_effect_preview_source({}, 0, 0);   // os outros testes usam a cartela
    std::vector<u8> plate;
    AUREA_CHECK(g.renderer.render_effect_preview(g.effects, effect_type_id(effect_keys::kSaturation), 160, 100, plate).ok());
    AUREA_CHECK(plate != rgba);
}

// As cenas próprias da imagem do catálogo: cada efeito citado existe e cada
// parâmetro citado também (um id errado seria ignorado em silêncio).
AUREA_TEST(Gpu, EffectThumbTuningNamesExist) {
    AUREA_REQUIRE_GPU();
    Gpu& g = gpu();
    u32 tuned = 0, art = 0;
    for (u32 i = 0; i < g.effects.count(); ++i) {
        const char* key = g.effects.at(i).info().key;
        if (!effect_thumb_art(key).empty()) {
            std::vector<u8> rgba;
            AUREA_CHECK(effect_thumb_art_rgba(key, 64, 64, rgba) && rgba.size() == 64 * 64 * 4);
            ++art;
        }
        const EffectThumbTuning* t = effect_thumb_tuning(key);
        if (!t) continue;
        ++tuned;
        const ParameterRegistry& ps = g.effects.params_at(i);
        for (const EffectThumbValue& v : t->values) {
            bool found = false;
            for (u32 k = 0; k < ps.count(); ++k) found = found || std::string_view(ps.at(k).id) == v.param;
            if (!found) std::printf("\n    %s sem parametro %s", key, v.param);
            AUREA_CHECK(found);
        }
    }
    AUREA_CHECK_EQ(tuned, effect_thumb_tuning_count());
    AUREA_CHECK_EQ(art, effect_thumb_art_count());
}

// Auditoria das prévias sobre a foto real (opcional): AUREA_PREVIEW_AUDIT=<jpg>
// [AUREA_PREVIEW_DUMP=<pasta>]. Mede, por efeito, a fração de pixels estourados
// (branco) e apagados (preto): um card que vira só branco ou só preto não diz
// nada do efeito.
extern "C" unsigned char* stbi_load_from_memory(const unsigned char*, int, int*, int*, int*, int);
extern "C" void stbi_image_free(void*);
AUREA_TEST(Gpu, EffectPreviewAuditOnThePhoto) {
    const char* path = std::getenv("AUREA_PREVIEW_AUDIT");
    if (!path || !*path) return;
    AUREA_REQUIRE_GPU();
    Gpu& g = gpu();
    std::FILE* f = std::fopen(path, "rb");
    AUREA_CHECK(f != nullptr);
    if (!f) return;
    std::vector<u8> bytes;
    u8 buf[65536];
    for (usize n; (n = std::fread(buf, 1, sizeof(buf), f)) > 0;) bytes.insert(bytes.end(), buf, buf + n);
    std::fclose(f);
    int w = 0, h = 0, c = 0;
    u8* px = stbi_load_from_memory(bytes.data(), static_cast<int>(bytes.size()), &w, &h, &c, 4);
    AUREA_CHECK(px != nullptr);
    if (!px) return;
    const std::vector<u8> source(px, px + static_cast<usize>(w) * h * 4);
    const u32 sw = static_cast<u32>(w), sh = static_cast<u32>(h);
    g.renderer.set_effect_preview_source(source, sw, sh);
    stbi_image_free(px);
    const char* dump = std::getenv("AUREA_PREVIEW_DUMP");
    constexpr u32 W = 256, H = 256;
    // A foto sem efeito, no mesmo quadro: quanto a miniatura difere dela.
    std::vector<u8> plain(static_cast<usize>(W) * H * 4);
    for (u32 y = 0; y < H; ++y) for (u32 x = 0; x < W; ++x) for (u32 k = 0; k < 4; ++k) {
        const u32 x0 = x * sw / W, x1 = std::max(x0 + 1, (x + 1) * sw / W), y0 = y * sh / H, y1 = std::max(y0 + 1, (y + 1) * sh / H);
        u32 sum = 0;
        for (u32 j = y0; j < y1; ++j) for (u32 i = x0; i < x1; ++i) sum += source[(static_cast<usize>(j) * sw + i) * 4 + k];
        plain[(static_cast<usize>(y) * W + x) * 4 + k] = static_cast<u8>(sum / ((x1 - x0) * (y1 - y0)));
    }
    if (std::getenv("AUREA_PREVIEW_PARAMS")) {
        for (u32 i = 0; i < g.effects.count(); ++i) {
            const Effect& e = g.effects.at(i);
            const ParameterRegistry& ps = g.effects.params_at(i);
            EffectInstance inst;
            initialize_instance(inst, ps);
            std::vector<ParamValue> demo(ps.count());
            for (u32 k = 0; k < ps.count(); ++k) demo[k] = inst.params[k].constant;
            (void)e.demo_values(inst, demo);
            for (u32 k = 0; k < ps.count(); ++k) {
                const ParamSpec& q = ps.at(k);
                std::printf("\nPAR %s %u %s t%u def=%g,%g,%g demo=%g,%g,%g,%g [%g..%g]", e.info().key, k, q.id, static_cast<u32>(q.type),
                            q.defaultValue.v[0], q.defaultValue.v[1], q.defaultValue.v[2], demo[k].v[0], demo[k].v[1], demo[k].v[2],
                            demo[k].v[3], q.minValue, q.maxValue);
                for (u32 n = 0; n < q.enumCount && q.enumLabels; ++n) std::printf("|%s", q.enumLabels[n]);
            }
        }
    }
    for (u32 i = 0; i < g.effects.count(); ++i) {
        const Effect& e = g.effects.at(i);
        std::vector<u8> rgba;
        const Status st = g.renderer.render_effect_thumbnail(g.effects, e.type_id(), W, H, rgba);
        if (!st.ok()) {
            std::printf("\n    AUD %s sem-previa classe=%u %s", e.info().key, static_cast<u32>(e.effect_class()), st.message().data());
            continue;
        }
        f64 diff = 0.0;
        u32 white = 0, black = 0, changed = 0;
        for (u32 p = 0; p < W * H; ++p) {
            const u8* q = &rgba[p * 4];
            const u8* o = &plain[p * 4];
            if (std::min({q[0], q[1], q[2]}) >= 245) ++white;
            if (std::max({q[0], q[1], q[2]}) <= 12) ++black;
            const int d = std::abs(q[0] - o[0]) + std::abs(q[1] - o[1]) + std::abs(q[2] - o[2]);
            diff += d / 3.0;
            if (d > 24) ++changed;
        }
        const f64 n = W * H;
        std::printf("\n    AUD %s dif=%.2f mudou=%.1f branco=%.1f preto=%.1f classe=%u", e.info().key, diff / n, 100.0 * changed / n,
                    100.0 * white / n, 100.0 * black / n, static_cast<u32>(e.effect_class()));
        if (dump && *dump) {
            test::Image8 img{W, H, rgba};
            (void)test::write_png(std::string(dump) + "/" + e.info().key + ".png", img);
        }
    }
    std::printf("\n");
    g.renderer.set_effect_preview_source({}, 0, 0);
}

// Efeito que aumenta a área da camada não pode ESTICAR a borda da imagem para
// fora (amostrador repetindo o último pixel): fora da imagem é transparente, e
// só o que o efeito desloca/espalha de verdade aparece lá. Mede, a cada
// distância fora da caixa da camada, a fração de pixels que não são fundo.
namespace {
f32 outside_fill(const FloatImage& img, u32 x0, u32 y0, u32 x1, u32 y1, u32 d) {
    u32 hit = 0, n = 0;
    auto lit = [&](u32 x, u32 y) {
        const Vec4 c = img.v(x, y);
        ++n;
        if (c.x + c.y + c.z > 0.03f) ++hit;
    };
    for (u32 y = y0 + 8; y < y1 - 8; ++y) { lit(x0 - d, y); lit(x1 - 1 + d, y); }
    for (u32 x = x0 + 8; x < x1 - 8; ++x) { lit(x, y0 - d); lit(x, y1 - 1 + d); }
    return n ? static_cast<f32>(hit) / static_cast<f32>(n) : 0.0f;
}
} // namespace

AUREA_TEST(Gpu, EffectsDoNotStretchTheLayerEdgeOutward) {
    AUREA_REQUIRE_GPU();
    static const char* const kKeys[] = {
        effect_keys::kTurbulence, effect_keys::kWaveWarp, effect_keys::kWarp, effect_keys::kRippleDissolve,
        effect_keys::kShake, effect_keys::kGlitchify, effect_keys::kVhs, effect_keys::kUniVhs,
        effect_keys::kSignal, effect_keys::kCrossGlitch, effect_keys::kHoloMatrix, effect_keys::kFilmDamage,
        effect_keys::kJpegDamage, effect_keys::kPixelSort, effect_keys::kHalftone, effect_keys::kMinimax,
        effect_keys::kUnsharp, effect_keys::kLensBlur, effect_keys::kDeepGlow,
    };
    constexpr u32 kComp = 320, kSide = 160, kX0 = (kComp - kSide) / 2, kX1 = kX0 + kSide;
    // Xadrez de 8 px (verde/azul): conteúdo deslocado para fora não é uniforme.
    ImagePixels px = uniform_image(kSide, kSide, 0, 0, 0);
    for (u32 y = 0; y < kSide; ++y) for (u32 x = 0; x < kSide; ++x) {
        u8* p = &px.rgba[(static_cast<usize>(y) * kSide + x) * 4];
        const bool a = ((x / 8) + (y / 8)) % 2 == 0;
        p[0] = 40; p[1] = a ? 200 : 60; p[2] = a ? 60 : 200;
    }
    const bool verbose = std::getenv("AUREA_EDGE_VERBOSE") != nullptr;
    for (const char* key : kKeys) {
        Scene s(kComp, kComp);
        const LayerId id = s.image(px, kComp * 0.5f, kComp * 0.5f);
        EffectInstance& e = s.add_effect(id, key);
        const Effect* fx = gpu().effects.find(e.type);
        AUREA_CHECK(fx != nullptr);
        if (!fx) continue;
        std::vector<ParamValue> v(e.params.size());
        for (usize i = 0; i < v.size(); ++i) v[i] = e.params[i].constant;
        if (fx->demo_values(e, v)) for (usize i = 0; i < v.size(); ++i) e.params[i].constant = v[i];
        const FloatImage img = s.render(FrameIndex{12});
        const f32 f2 = outside_fill(img, kX0, kX0, kX1, kX1, 2);
        const f32 f24 = outside_fill(img, kX0, kX0, kX1, kX1, 24);
        const f32 f48 = outside_fill(img, kX0, kX0, kX1, kX1, 48);
        if (verbose) std::printf("\n    %-30s fora a 2px %5.1f%%  24px %5.1f%%  48px %5.1f%%", key, f2 * 100, f24 * 100, f48 * 100);
        // Esticada, a borda enche a margem inteira (~100% em qualquer distância
        // até o alcance do efeito). Sem esticar, longe da caixa sobra pouco.
        AUREA_CHECK_MSG(f48 < 0.35f, key);
    }
    if (verbose) std::printf("\n");
}

// Keyframe em parâmetro do Aurea Particular: o valor do instante chega à UI e
// ao desenho; e o projeto v21 (campos novos + trilha) volta igual do disco.
AUREA_TEST(Gpu, ParticularParamsAnimateAndSurviveSaveReopen) {
    AUREA_REQUIRE_GPU();
    Scene3DRig rig(320, 180);
    auto id = rig.e.add_particles(0);
    AUREA_CHECK(id.ok());
    if (!id.ok()) return;
    auto key = [&](ParticleParam p, i64 f, f32 v) {
        Command c;
        c.type = CommandType::KeyframeInsert;
        c.keyframe.track.layer = LayerId::unpack(*id);
        c.keyframe.track.property = TrackProperty::ParticleParam;
        c.keyframe.track.effectIndex = kInvalidIndex;
        c.keyframe.track.effectParamIndex = static_cast<u32>(p);
        c.keyframe.time = FrameIndex{f};
        c.keyframe.value = v;
        AUREA_CHECK(rig.e.apply_command(c).ok());
    };
    auto seekTo = [&](i64 f) {
        Command c;
        c.type = CommandType::PlaybackSeek;
        c.seek.time = tick_at(FrameIndex{f}, 30.0);
        AUREA_CHECK(rig.e.apply_command(c).ok());
    };
    key(ParticleParam::StartSize, 0, 2.0f);
    key(ParticleParam::StartSize, 60, 40.0f);
    AUREA_CHECK(rig.e.set_particle_param(*id, static_cast<u32>(ParticleParam::ColorRandom), 0.5f));
    AUREA_CHECK(rig.e.set_particle_param(*id, static_cast<u32>(ParticleParam::Collision),
                                         static_cast<f32>(ParticleCollision::Sphere)));
    std::vector<f32> q(static_cast<usize>(ParticleParam::Count));
    seekTo(30);
    AUREA_CHECK(rig.e.query_particles(*id, q.data()));
    const f32 mid = q[static_cast<usize>(ParticleParam::StartSize)];
    const Image8 small = rig.capture(320);
    seekTo(60);
    const Image8 big = rig.capture(320);
    std::printf("    tamanho animado: quadro 30 = %.2f; cobertura 30 %.4f -> 60 %.4f\n", mid, coverage(small), coverage(big));
    AUREA_CHECK_NEAR(mid, 21.0, 0.5);
    AUREA_CHECK(coverage(big) > coverage(small));

    const std::string path = std::string(std::getenv("TEMP") ? std::getenv("TEMP") : ".") + "/aurea_teste_particular.aurea";
    AUREA_CHECK(rig.e.save_project(path.c_str()).ok());
    AUREA_CHECK(rig.e.load_project(path.c_str()).ok());
    seekTo(60);
    const Image8 again = rig.capture(320);
    AUREA_CHECK(rig.e.query_particles(*id, q.data()));
    u32 worst = 0;
    for (usize i = 0; i < big.rgba.size() && i < again.rgba.size(); ++i)
        worst = std::max<u32>(worst, static_cast<u32>(std::abs(big.rgba[i] - again.rgba[i])));
    std::printf("    salvo e reaberto: diferenca %u\n", worst);
    AUREA_CHECK(worst == 0);
    AUREA_CHECK_NEAR(q[static_cast<usize>(ParticleParam::ColorRandom)], 0.5, 1e-6);
    AUREA_CHECK_NEAR(q[static_cast<usize>(ParticleParam::Collision)], static_cast<f64>(ParticleCollision::Sphere), 1e-6);
    std::remove(path.c_str());
}

// -----------------------------------------------------------------------------
// Partículas no espaço da cena (8.2, frente C): cena 3D com profundidade,
// câmera, Null 3D, espaço mundo/local, emissão no nascimento, desfoque por
// tempo, seek e salvar/reabrir.
// -----------------------------------------------------------------------------
namespace {

Composition* current_comp(Engine& e) { return e.project()->timeline().composition(e.project()->timeline().current()); }

/// Partícula de medida: ponto parado no centro, sem forças, quadrado opaco
/// branco de tamanho fixo — a caixa acesa mede posição e tamanho.
u64 measuring_particles(Engine& e, f32 size, f32 rate, f32 life) {
    auto r = e.add_particles(0);
    AUREA_CHECK(r.ok());
    if (!r.ok()) return 0;
    Layer* l = current_comp(e)->layer(LayerId::unpack(*r));
    ParticleData& p = l->particles;
    p.emitterType = static_cast<u32>(ParticleEmitter::Point);
    p.emitterSize = Vec2{0, 0};
    p.emitterOffset = Vec2{0, 0};
    p.rate = rate; p.burst = 0; p.lifetime = life; p.lifeRandom = 0;
    p.speed = 0; p.speedRandom = 0; p.spread = 0; p.direction = 0;
    p.gravity = Vec3{0, 0, 0}; p.wind = Vec3{0, 0, 0}; p.drag = 0;
    p.turbulence = 0; p.vortex = 0; p.attractor = 0; p.inheritVelocity = 0;
    p.trailLength = 0; p.auxCount = 0; p.collision = 0;
    p.startSize = size; p.endSize = size;
    p.startOpacity = 1; p.endOpacity = 1;
    p.startColor = Vec4{1, 1, 1, 1}; p.endColor = Vec4{1, 1, 1, 1};
    p.particleType = static_cast<u32>(ParticleShape::Square);
    p.softness = 0; p.rotation = 0; p.rotationRandom = 0; p.spin = 0;
    p.sizeRandom = 0; p.opacityRandom = 0; p.colorRandom = 0;
    p.blendMode = 0;
    p.maxParticles = 20000;
    return *r;
}

/// Câmera ativa na posição (px do mundo), olhando para +Z.
u64 add_test_camera(Engine& e, Vec3 pos, f32 fovDeg) {
    Composition* comp = current_comp(e);
    const LayerId cid = comp->add_layer(LayerKind::Camera, "camera de teste");
    Layer* c = comp->layer(cid);
    c->start = FrameIndex{0};
    c->end = comp->duration();
    c->transform.anchor = Vec3{0, 0, 0};
    c->transform.position = pos;
    c->camera.fov = fovDeg;
    c->camera.active = true;
    return cid.pack();
}

/// A câmera padrão de uma composição de 180 px de altura: z = −216, FOV 45,24°.
constexpr f32 kDefaultFov180 = 45.2397f;

f32 box_cx(const Box8& b) { return 0.5f * static_cast<f32>(b.x0 + b.x1); }

u32 count_where(const Image8& img, u32 x0, u32 y0, u32 x1, u32 y1, bool (*pred)(const u8*)) {
    u32 n = 0;
    for (u32 y = y0; y <= y1 && y < img.height; ++y)
        for (u32 x = x0; x <= x1 && x < img.width; ++x) n += pred(img.at(x, y)) ? 1u : 0u;
    return n;
}
bool is_white(const u8* p) { return p[0] > 200 && p[1] > 200 && p[2] > 200; }
bool is_lit(const u8* p) { return p[0] > 8 || p[1] > 8 || p[2] > 8; }

void particle_key(Engine& e, u64 pid, ParticleParam p, i64 f, f32 v) {
    Command c;
    c.type = CommandType::KeyframeInsert;
    c.keyframe.track.layer = LayerId::unpack(pid);
    c.keyframe.track.property = TrackProperty::ParticleParam;
    c.keyframe.track.effectIndex = kInvalidIndex;
    c.keyframe.track.effectParamIndex = static_cast<u32>(p);
    c.keyframe.time = FrameIndex{f};
    c.keyframe.value = v;
    AUREA_CHECK(e.apply_command(c).ok());
}

} // namespace

AUREA_TEST(Gpu, Particles3DAreHiddenBehindPlanesAndModelsAndShownInFront) {
    AUREA_REQUIRE_GPU();
    // Partículas 3D brancas cobrindo o quadro, com um oclusor opaco ACIMA na
    // pilha: atrás dele em profundidade = escondidas; na frente = visíveis.
    auto run = [&](f32 partZ, bool model) {
        Scene3DRig rig(320, 180);
        const u64 pid = measuring_particles(rig.e, 10.0f, 4000.0f, 5.0f);
        if (model) {
            ModelImport mi;
            mi.path = write_triangle_gltf(true, 1.0f, 0.0f, 0.0f);
            AUREA_CHECK(rig.e.import_model(mi).ok());
        } else {
            auto s = rig.e.add_shape(0);
            AUREA_CHECK(s.ok());
            if (!s.ok()) return 0u;
            Layer* sh = current_comp(rig.e)->layer(LayerId::unpack(*s));
            sh->shape.shapeType = 0;
            sh->shape.bounds = Rect{0, 0, 120, 120};
            sh->shape.cornerRadius = 0;
            sh->shape.strokeWidth = 0;
            sh->shape.filled = true;
            sh->shape.fillColor = Vec4{0, 0.3f, 1, 1};
            sh->transform.anchor = Vec3{60, 60, 0};
            sh->transform.position = Vec3{160, 90, 0};
            sh->transform.scale = Vec3{1, 1, 1};
            sh->threeD = true;
        }
        Layer* pl = current_comp(rig.e)->layer(LayerId::unpack(pid));
        pl->threeD = true;
        pl->particles.emitterType = static_cast<u32>(ParticleEmitter::Box);
        pl->particles.emitterSize = Vec2{320, 180};
        pl->transform.position.z = partZ;
        seek_frame(rig.e, 30);
        const Image8 img = rig.capture(320);
        return count_where(img, 157, 87, 163, 93, is_white);   // 49 px no meio do oclusor
    };
    const u32 behindPlane = run(100.0f, false), frontPlane = run(-100.0f, false);
    const u32 behindModel = run(100.0f, true), frontModel = run(-100.0f, true);
    std::printf("    particulas 3D (px brancos no centro, de 49): plano atras %u / frente %u; modelo atras %u / frente %u\n",
                behindPlane, frontPlane, behindModel, frontModel);
    AUREA_CHECK_EQ(behindPlane, 0u);
    AUREA_CHECK(frontPlane > 30u);
    AUREA_CHECK_EQ(behindModel, 0u);
    AUREA_CHECK(frontModel > 30u);
}

AUREA_TEST(Gpu, ParticleBurstDoesNotInterruptContinuousEmission) {
    AUREA_REQUIRE_GPU();
    for (bool animated : {false, true}) {
        Scene3DRig rig(320, 180);
        const u64 id = measuring_particles(rig.e, 8, 10, 1);
        auto emitter = [&]() { return current_comp(rig.e)->layer(LayerId::unpack(id)); };
        emitter()->particles.speed = 60;
        if (animated) {
            particle_key(rig.e, id, ParticleParam::Speed, 0, 60);
            particle_key(rig.e, id, ParticleParam::Speed, 45, 80);
        }
        seek_frame(rig.e, 90);
        const Image8 continuous = rig.capture(320);
        AUREA_CHECK(coverage(continuous) > 0.002f);
        emitter()->particles.burst = 100;
        // Burst died at 1s; at 3s adding it must not change continuous
        // particle birth times or leave a multi-second emission gap.
        const Image8 afterBurst = rig.capture(320);
        AUREA_CHECK(max_diff(continuous, afterBurst) <= 2);
        seek_frame(rig.e, 45);
        (void)rig.capture(320);
        seek_frame(rig.e, 90);
        AUREA_CHECK(max_diff(continuous, rig.capture(320)) <= 2);
        const std::string path = std::string(std::getenv("TEMP") ? std::getenv("TEMP") : ".") + "/aurea_particles_burst_flow.aurea";
        AUREA_CHECK(rig.e.save_project(path.c_str()).ok());
        AUREA_CHECK(rig.e.load_project(path.c_str()).ok());
        seek_frame(rig.e, 90);
        AUREA_CHECK(max_diff(continuous, rig.capture(320)) <= 2);
        std::remove(path.c_str());
    }
}

AUREA_TEST(Gpu, Particles3DFollowTheCamera) {
    AUREA_REQUIRE_GPU();
    // Um bloco de partículas de 20 px no centro, visto pela câmera: longe =
    // menor, FOV fechado = maior, girar = sai do centro, câmera animada = muda
    // entre quadros.
    Scene3DRig rig(320, 180);
    const u64 pid = measuring_particles(rig.e, 20.0f, 30.0f, 5.0f);
    const u64 cid = add_test_camera(rig.e, Vec3{160, 90, -216}, kDefaultFov180);
    current_comp(rig.e)->layer(LayerId::unpack(pid))->threeD = true;
    auto cam = [&]() { return current_comp(rig.e)->layer(LayerId::unpack(cid)); };
    seek_frame(rig.e, 20);
    const Box8 base = lit_box(rig.capture(320));
    cam()->transform.position.z = -432.0f;
    const Box8 far = lit_box(rig.capture(320));
    cam()->transform.position.z = -216.0f;
    cam()->camera.fov = 2.0f * std::atan(0.5f * std::tan(kDefaultFov180 * 0.5f * kDeg2Rad)) / kDeg2Rad;   // zoom 2x
    const Box8 narrow = lit_box(rig.capture(320));
    cam()->camera.fov = kDefaultFov180;
    cam()->transform.rotation = Vec3{0, 15, 0};
    const Box8 turned = lit_box(rig.capture(320));
    cam()->transform.rotation = Vec3{0, 0, 0};
    Track& pz = cam()->tracks.get_or_create(TrackProperty::PositionZ);
    pz.set(FrameIndex{0}, -216.0f);
    pz.set(FrameIndex{60}, -432.0f);
    seek_frame(rig.e, 0);
    const Box8 a0 = lit_box(rig.capture(320));
    seek_frame(rig.e, 60);
    const Box8 a60 = lit_box(rig.capture(320));
    std::printf("    camera: base %ux%u em x %.1f; longe %u; zoom 2x %u; girada Y15 x %.1f; animada q0 %u -> q60 %u\n",
                base.w(), base.h(), box_cx(base), far.w(), narrow.w(), box_cx(turned), a0.w(), a60.w());
    AUREA_CHECK(base.w() >= 19 && base.w() <= 22);
    AUREA_CHECK(std::fabs(box_cx(base) - 160.0f) < 2.0f);
    AUREA_CHECK(far.w() >= 9 && far.w() <= 12);
    AUREA_CHECK(narrow.w() >= 39 && narrow.w() <= 43);
    AUREA_CHECK(std::fabs(box_cx(turned) - 160.0f) > 30.0f);
    AUREA_CHECK(a0.w() >= 19 && a0.w() <= 22);
    AUREA_CHECK(a60.w() >= 9 && a60.w() <= 12);
}

namespace {
void lens_param(Engine& e, u64 cam, u32 param, f32 value) {
    Command c;
    c.type = CommandType::LayerSetCameraParam;
    c.shape_param = ShapeParamPayload{LayerId::unpack(cam), param, value};
    AUREA_CHECK(e.apply_command(c).ok());
}
/// Pixels de BORDA de um canal (nem fundo, nem cheio): cresce com o desfoque.
u32 partial_pixels(const Image8& img, u32 channel, u32 x0, u32 x1) {
    u32 n = 0;
    for (u32 y = 0; y < img.height; ++y)
        for (u32 x = x0; x < x1 && x < img.width; ++x) {
            const u8 v = img.at(x, y)[channel];
            n += v > 20 && v < 235 ? 1u : 0u;
        }
    return n;
}
} // namespace

AUREA_TEST(Gpu, Scene3DLensFocalLengthZoomsTheRenderedProjection) {
    AUREA_REQUIRE_GPU();
    // A distância focal muda a PROJEÇÃO: com a câmera parada, o modelo no
    // plano Z=0 dobra de tamanho de 24 para 48 mm; o keyframe de mm chega no
    // mesmo quadro que o valor parado.
    Scene3DRig rig(320, 180);
    ModelImport mi;
    mi.path = write_triangle_gltf(true, 1.0f, 0.0f, 0.0f);
    const Result<u64> model = rig.e.import_model(mi);
    AUREA_CHECK(model.ok());
    if (!model.ok()) return;
    current_comp(rig.e)->layer(LayerId::unpack(*model))->transform.scale = Vec3{0.35f, 0.35f, 0.35f};
    const Result<u64> cam = rig.e.add_camera();
    AUREA_CHECK(cam.ok());
    if (!cam.ok()) return;
    lens_param(rig.e, *cam, 0, 24.0f);
    const Box8 w24 = lit_box(rig.capture(320));
    lens_param(rig.e, *cam, 0, 48.0f);
    const Box8 w48 = lit_box(rig.capture(320));
    Command k;
    k.type = CommandType::KeyframeInsert;
    k.keyframe.track = TrackRef{LayerId::unpack(*cam), TrackProperty::FocalLength, kInvalidIndex, 0};
    k.keyframe.time = FrameIndex{0};
    k.keyframe.value = 24.0f;
    AUREA_CHECK(rig.e.apply_command(k).ok());
    k.keyframe.time = FrameIndex{60};
    k.keyframe.value = 48.0f;
    AUREA_CHECK(rig.e.apply_command(k).ok());
    seek_frame(rig.e, 0);
    const Box8 k0 = lit_box(rig.capture(320));
    seek_frame(rig.e, 60);
    const Box8 k60 = lit_box(rig.capture(320));
    std::printf("    lente: 24mm %ux%u, 48mm %ux%u; keyframes q0 %u / q60 %u px\n", w24.w(), w24.h(), w48.w(), w48.h(), k0.w(), k60.w());
    AUREA_CHECK(w24.w() > 10);
    const f32 ratio = static_cast<f32>(w48.w()) / static_cast<f32>(std::max(1u, w24.w()));
    AUREA_CHECK_NEAR(ratio, 2.0f, 0.12f);
    AUREA_CHECK(k0.w() + 1 >= w24.w() && k0.w() <= w24.w() + 1);
    AUREA_CHECK(k60.w() + 1 >= w48.w() && k60.w() <= w48.w() + 1);
}

AUREA_TEST(Gpu, ReimportingAChangedModelFileLoadsTheNewContent) {
    AUREA_REQUIRE_GPU();
    // O mesmo arquivo de novo divide o asset (8346a14b1); exportado por cima com
    // outro conteúdo no mesmo caminho e tamanho, é outro modelo.
    Scene3DRig rig(320, 180);
    ModelImport mi;
    mi.path = write_triangle_gltf(true, 1.0f, 0.0f, 0.0f);
    const Result<u64> red = rig.e.import_model(mi);
    const Result<u64> again = rig.e.import_model(mi);
    AUREA_CHECK(write_triangle_gltf(true, 0.0f, 1.0f, 0.0f) == mi.path);
    const Result<u64> green = rig.e.import_model(mi);
    AUREA_CHECK(red.ok() && again.ok() && green.ok());
    if (!red.ok() || !again.ok() || !green.ok()) return;
    const auto scene = [&](u64 id) { return current_comp(rig.e)->layer(LayerId::unpack(id))->model.scene.pack(); };
    AUREA_CHECK_EQ(scene(*red), scene(*again));
    AUREA_CHECK(scene(*green) != scene(*red));
    const Image8 img = rig.capture(320);   // a última camada fica na frente
    const u8* c = img.at(160, 90);
    AUREA_CHECK(c[1] > 200 && c[0] < 40);
}

AUREA_TEST(Gpu, Scene3DDepthOfFieldBlursOutOfFocusAndKeepsTheFocusPlaneSharp) {
    AUREA_REQUIRE_GPU();
    // Vermelho no plano de foco (Z=0, 432 px da câmera), verde 1200 px atrás,
    // os dois do mesmo tamanho na tela. 50 mm f/1.4, força 2.
    Scene3DRig rig(640, 360);
    ModelImport red;
    red.path = write_triangle_gltf(true, 1.0f, 0.0f, 0.0f);
    const Result<u64> near = rig.e.import_model(red);
    ModelImport green;
    green.path = write_triangle_gltf(true, 0.0f, 1.0f, 0.0f);
    const Result<u64> far = rig.e.import_model(green);
    AUREA_CHECK(near.ok() && far.ok());
    if (!near.ok() || !far.ok()) return;
    Layer* n = current_comp(rig.e)->layer(LayerId::unpack(*near));
    n->transform.scale = Vec3{0.4f, 0.4f, 0.4f};
    n->transform.position.x -= 90.0f;
    Layer* f = current_comp(rig.e)->layer(LayerId::unpack(*far));
    const f32 grow = 0.4f * (432.0f + 1200.0f) / 432.0f;
    f->transform.scale = Vec3{grow, grow, grow};
    f->transform.position.x += 341.0f;
    f->transform.position.z += 1200.0f;
    const Result<u64> cam = rig.e.add_camera();
    AUREA_CHECK(cam.ok());
    if (!cam.ok()) return;
    lens_param(rig.e, *cam, 0, 50.0f);
    lens_param(rig.e, *cam, 3, 1.4f);
    lens_param(rig.e, *cam, 4, 2.0f);
    const Image8 sharp = rig.capture(640);
    lens_param(rig.e, *cam, 1, 1.0f);
    const Image8 dof = rig.capture(640);
    (void)write_png("scene3d_dof_off.png", sharp);
    (void)write_png("scene3d_dof_on.png", dof);
    const u32 redOff = partial_pixels(sharp, 0, 0, 320), redOn = partial_pixels(dof, 0, 0, 320);
    const u32 greenOff = partial_pixels(sharp, 1, 320, 640), greenOn = partial_pixels(dof, 1, 320, 640);
    // Entre os dois (fundo transparente): nem halo do nítido, nem vazamento.
    u32 between = 0;
    for (u32 y = 150; y < 210; ++y) for (u32 x = 300; x < 340; ++x) between = std::max<u32>(between, dof.at(x, y)[0] + dof.at(x, y)[1]);
    const Box8 redBox = lit_box(sharp);
    std::printf("    DOF: borda do vermelho (foco) %u -> %u px; do verde (longe) %u -> %u px; entre %u; vermelho x %u..%u\n",
                redOff, redOn, greenOff, greenOn, between, redBox.x0, redBox.x1);
    AUREA_CHECK(redOff > 50 && greenOff > 50);
    // O plano de foco continua nítido (a borda quase não muda)...
    AUREA_CHECK(redOn <= redOff + redOff / 3 + 20);
    AUREA_CHECK(redOn + redOff / 3 + 20 >= redOff);
    // ...e o que está longe desfoca de verdade (a borda vira uma faixa larga).
    AUREA_CHECK(greenOn > 4 * greenOff);
    AUREA_CHECK(between < 16);
    // O miolo do verde continua cheio (o desfoque espalha a borda, não apaga).
    AUREA_CHECK(dof.at(477, 200)[1] > 200);
    // Foco no verde: agora o vermelho (perto) é que desfoca.
    lens_param(rig.e, *cam, 2, 1632.0f);
    const Image8 swapped = rig.capture(640);
    const u32 redSwapped = partial_pixels(swapped, 0, 0, 320), greenSwapped = partial_pixels(swapped, 1, 320, 640);
    std::printf("    DOF com foco no verde: vermelho %u px, verde %u px\n", redSwapped, greenSwapped);
    AUREA_CHECK(redSwapped > 3 * redOff);
    AUREA_CHECK(greenSwapped <= greenOff + greenOff / 3 + 20);
}

AUREA_TEST(Gpu, Scene3DMorphShadowsMatchDeformedGeometry) {
    AUREA_REQUIRE_GPU();
    auto capture = [&](bool morph, bool shadows, bool large) {
        Scene3DRig rig(320, 180);
        ModelImport mi;
        mi.path = std::string(AUREA_TEST_DATA_DIR) + "/morph-shadow" + (large ? "-large" : "") + (morph ? ".gltf" : "-reference.gltf");
        const auto id = rig.e.import_model(mi);
        AUREA_CHECK(id.ok());
        if (!id.ok()) return Image8{};
        Layer* layer = current_comp(rig.e)->layer(LayerId::unpack(*id));
        layer->model.animationClip = morph ? 0 : -1;
        layer->model.castShadows = shadows;
        layer->model.unitScale = 60;
        layer->model.pivot = Vec3{0, 0, 0};
        {
            // Caster leaves the camera/frustum's rest bounds, but its nearly
            // vertical light still projects a visible shadow onto the floor.
            auto* comp = current_comp(rig.e);
            const auto light = comp->add_layer(LayerKind::Light, "morph shadow light");
            auto* l = comp->layer(light);
            l->start = FrameIndex{0}; l->end = comp->duration();
            l->light.kind = LightKind::Directional;
            l->light.intensity = 3;
            l->light.castShadows = true;
            l->transform.rotation.y = large ? 2.862405f : 25.f;
        }
        seek_frame(rig.e, 15); // Morph is 0.5 * delta X=0.6, matching reference X=0.3.
        return rig.capture(320);
    };
    for (bool large : {false, true}) {
    const Image8 actual = capture(true, true, large);
    const Image8 expected = capture(false, true, large);
    const Image8 unshadowed = capture(false, false, large);
    AUREA_CHECK_EQ(actual.rgba.size(), expected.rgba.size());
    AUREA_CHECK_EQ(actual.rgba.size(), unshadowed.rgba.size());
    if (actual.rgba.empty() || actual.rgba.size() != expected.rgba.size() || actual.rgba.size() != unshadowed.rgba.size()) return;
    u32 darkPixels = 0;
    f64 error = 0;
    for (usize i = 0; i < actual.rgba.size(); i += 4) {
        if (int(unshadowed.rgba[i]) - int(expected.rgba[i]) > 8) ++darkPixels;
        for (usize c = 0; c < 3; ++c) error += std::abs(actual.rgba[i + c] - expected.rgba[i + c]);
    }
    error /= actual.rgba.size() / 4 * 3;
    std::printf("    morph shadow large=%d: %u visible shadow pixels, deformed/reference mean error %.4f\n", large, darkPixels, error);
    AUREA_CHECK(darkPixels > 20);
    AUREA_CHECK(error < 0.1);
    }
}

// --- Sombra suave (PCSS), estabilidade, acne e luz pontual física ---------------
namespace {

/// Quadrados virados para +Z (o observador do glTF), um material cinza fosco
/// com luz. z = distância até a "parede" (o quadrado de z = 0).
struct ShadowQuad { f32 x, y, z, half; };

std::string write_quads_gltf(const char* name, const std::vector<ShadowQuad>& quads) {
    std::vector<f32> pos;
    std::vector<u16> idx;
    f32 lo[3] = {1e30f, 1e30f, 1e30f}, hi[3] = {-1e30f, -1e30f, -1e30f};
    for (const ShadowQuad& q : quads) {
        const u16 b = static_cast<u16>(pos.size() / 3);
        const f32 c[4][2] = {{-1, -1}, {1, -1}, {1, 1}, {-1, 1}};
        for (const auto& k : c) {
            const f32 p[3] = {q.x + k[0] * q.half, q.y + k[1] * q.half, q.z};
            for (int a = 0; a < 3; ++a) { pos.push_back(p[a]); lo[a] = std::min(lo[a], p[a]); hi[a] = std::max(hi[a], p[a]); }
        }
        for (u16 t : {0, 1, 2, 0, 2, 3}) idx.push_back(static_cast<u16>(b + t));
    }
    if (idx.size() % 2) idx.push_back(0);
    const usize posBytes = pos.size() * 4, idxBytes = idx.size() * 2;
    std::vector<u8> bin(posBytes + idxBytes);
    std::memcpy(bin.data(), pos.data(), posBytes);
    std::memcpy(bin.data() + posBytes, idx.data(), idxBytes);
    static const char* b64 = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string enc;
    for (usize i = 0; i < bin.size(); i += 3) {
        const u32 v = (static_cast<u32>(bin[i]) << 16) | (i + 1 < bin.size() ? static_cast<u32>(bin[i + 1]) << 8 : 0u)
                    | (i + 2 < bin.size() ? bin[i + 2] : 0u);
        enc += b64[(v >> 18) & 63];
        enc += b64[(v >> 12) & 63];
        enc += i + 1 < bin.size() ? b64[(v >> 6) & 63] : '=';
        enc += i + 2 < bin.size() ? b64[v & 63] : '=';
    }
    std::string json(enc.size() + 2048, '\0');
    const int n = std::snprintf(json.data(), json.size(),
        R"({"asset":{"version":"2.0"},"scene":0,"scenes":[{"nodes":[0]}],"nodes":[{"mesh":0}],)"
        R"("meshes":[{"primitives":[{"attributes":{"POSITION":0},"indices":1,"material":0}]}],)"
        R"("materials":[{"pbrMetallicRoughness":{"baseColorFactor":[0.8,0.8,0.8,1],"metallicFactor":0,"roughnessFactor":1}}],)"
        R"("buffers":[{"byteLength":%u,"uri":"data:application/octet-stream;base64,%s"}],)"
        R"("bufferViews":[{"buffer":0,"byteOffset":0,"byteLength":%u},{"buffer":0,"byteOffset":%u,"byteLength":%u}],)"
        R"("accessors":[{"bufferView":0,"componentType":5126,"count":%u,"type":"VEC3","min":[%f,%f,%f],"max":[%f,%f,%f]},)"
        R"({"bufferView":1,"componentType":5123,"count":%u,"type":"SCALAR"}]})",
        static_cast<unsigned>(bin.size()), enc.c_str(), static_cast<unsigned>(posBytes), static_cast<unsigned>(posBytes),
        static_cast<unsigned>(idxBytes), static_cast<unsigned>(pos.size() / 3), lo[0], lo[1], lo[2], hi[0], hi[1], hi[2],
        static_cast<unsigned>(quads.size() * 6));
    json.resize(static_cast<usize>(std::max(n, 0)));
    const std::string path = std::string("aurea_teste_sombra_") + name + ".gltf";
    std::FILE* f = std::fopen(path.c_str(), "wb");
    if (f) { std::fwrite(json.data(), 1, json.size(), f); std::fclose(f); }
    return path;
}

/// Importa os quadrados com escala fixa (px por unidade) no centro da tela.
u64 import_quads(Scene3DRig& rig, const char* name, const std::vector<ShadowQuad>& quads, f32 unitScale, bool casts = true) {
    ModelImport mi;
    mi.path = write_quads_gltf(name, quads);
    const auto id = rig.e.import_model(mi);
    AUREA_CHECK(id.ok());
    if (!id.ok()) return 0;
    Layer* layer = current_comp(rig.e)->layer(LayerId::unpack(*id));
    layer->model.unitScale = unitScale;
    layer->model.pivot = Vec3{0, 0, 0};
    layer->model.castShadows = casts;
    return *id;
}

/// Direcional com sombra; rotação em graus (a luz aponta para +Z da layer).
Layer* add_shadow_light(Scene3DRig& rig, Vec3 rotationDeg, f32 intensity = 3.0f) {
    Composition* comp = current_comp(rig.e);
    const LayerId light = comp->add_layer(LayerKind::Light, "luz de sombra");
    Layer* l = comp->layer(light);
    l->start = FrameIndex{0};
    l->end = comp->duration();
    l->threeD = true;
    l->light.kind = LightKind::Directional;
    l->light.intensity = intensity;
    l->light.castShadows = true;
    l->transform.rotation = rotationDeg;
    return l;
}

f32 luma(const u8* p) { return 0.2126f * p[0] + 0.7152f * p[1] + 0.0722f * p[2]; }

} // namespace

// Parede de frente para a luz (e rasante a 70°): ela mesma projeta e recebe.
// Strength changes only shadowing; rotating the light must move its footprint.
AUREA_TEST(Gpu, Scene3DShadowStrengthAndDirection2129) {
    AUREA_REQUIRE_GPU();
    Scene3DRig rig(640,360);
    current_comp(rig.e)->environment().intensity=.1f;
    (void)import_quads(rig,"2129_receiver",{{0,0,0,1.6f}},100,false);
    (void)import_quads(rig,"2129_caster",{{0,0,1,.3f}},100,true);
    auto* light=add_shadow_light(rig,{0,40,0});
    auto capture=[&](f32 strength,f32 direction){ light->light.shadowStrength=strength;
        light->transform.rotation.y=direction;rig.e.request_render();return rig.capture(640); };
    const auto off=capture(0,40), half=capture(.5f,40), full=capture(1,40);
    const auto reverseOff=capture(0,-40), reverse=capture(1,-40);
    AUREA_CHECK(!off.rgba.empty()); if(off.rgba.empty())return;
    for(const auto* im:{&half,&full,&reverseOff,&reverse}) {
        AUREA_CHECK_EQ(im->rgba.size(),off.rgba.size());if(im->rgba.size()!=off.rgba.size())return;
    }
    double dark=0,mid=0,left=0,right=0,wx=0,rx=0;u32 pixels=0;
    for(u32 y=0;y<off.height;++y)for(u32 x=0;x<off.width;++x){
        const f32 a=luma(off.at(x,y)), b=luma(half.at(x,y)),c=luma(full.at(x,y));
        const f32 delta=std::max(0.f,a-c),rd=std::max(0.f,luma(reverseOff.at(x,y))-luma(reverse.at(x,y)));
        left+=delta;wx+=delta*x;right+=rd;rx+=rd*x;
        if(delta>20){++pixels;dark+=delta;mid+=a-b;AUREA_CHECK(b>=c-2&&b<=a+2);}
    }
    AUREA_CHECK(pixels>100); AUREA_CHECK(mid>dark*.2&&mid<dark*.8);
    AUREA_CHECK(left>1000&&right>1000);
    if(left>0&&right>0)AUREA_CHECK(std::abs(wx/left-rx/right)>40);
    light->light.castShadows=false;rig.e.request_render();const auto disabled=rig.capture(640);
    AUREA_CHECK_EQ(disabled.rgba.size(),reverseOff.rgba.size());
    if(disabled.rgba.size()==reverseOff.rgba.size()){
        u32 worst=0;for(usize i=0;i<disabled.rgba.size();++i)worst=std::max(worst,static_cast<u32>(std::abs(int(disabled.rgba[i])-int(reverseOff.rgba[i]))));
        AUREA_CHECK(worst<=2);
    }
}

// Parede de frente para a luz (e rasante a 70°): ela mesma projeta e recebe.
// Sem acne: praticamente nenhum pixel escurece em relação à mesma parede sem
// projetar sombra.
AUREA_TEST(Gpu, Scene3DShadowNoAcneOnLitPlane) {
    AUREA_REQUIRE_GPU();
    for (f32 angle : {0.0f, 45.0f, 70.0f}) {
        auto render = [&](bool casts) {
            Scene3DRig rig(480, 270);
            current_comp(rig.e)->environment().intensity = 0.1f;
            (void)import_quads(rig, "acne", {{0, 0, 0, 1.2f}}, 100, casts);
            (void)add_shadow_light(rig, Vec3{angle * 0.3f, angle, 0});
            return rig.capture(480);
        };
        const Image8 on = render(true), off = render(false);
        AUREA_CHECK_EQ(on.rgba.size(), off.rgba.size());
        if (on.rgba.size() != off.rgba.size() || on.rgba.empty()) return;
        u32 wall = 0, acne = 0;
        for (u32 y = 0; y < on.height; ++y) for (u32 x = 0; x < on.width; ++x) {
            const f32 b = luma(off.at(x, y));
            if (b < 12) continue;
            ++wall;
            acne += luma(on.at(x, y)) < b - 6.0f;
        }
        std::printf("    parede a %.0f graus: %u px iluminados, %u com acne\n", angle, wall, acne);
        AUREA_CHECK(wall > 20000);
        AUREA_CHECK(acne * 1000 <= wall);   // ≤ 0,1%
        if (angle == 70.0f) (void)write_png("scene3d_sombra_acne70.png", on);
    }
}

// PCSS: com o mesmo quadrado mais longe da parede, a borda da sombra abre.
// Mede a largura da transição (10%..90% do escurecimento) na linha do meio.
AUREA_TEST(Gpu, Scene3DShadowPenumbraWidensWithDistance) {
    AUREA_REQUIRE_GPU();
    auto width = [&](f32 z, const char* png) {
        auto render = [&](bool casts) {
            Scene3DRig rig(640, 360);
            current_comp(rig.e)->environment().intensity = 0.1f;
            (void)import_quads(rig, "parede", {{0, 0, 0, 1.6f}}, 100, false);
            (void)import_quads(rig, z > 0.5f ? "longe" : "perto", {{-0.3f, 0, z, 0.3f}}, 100, casts);
            (void)add_shadow_light(rig, Vec3{0, 40, 0});
            return rig.capture(640);
        };
        const Image8 on = render(true), off = render(false);
        if (on.rgba.size() != off.rgba.size() || on.rgba.empty()) return 0.0f;
        if (png) (void)write_png(png, on);
        // Linha do meio: o escurecimento relativo por coluna; a borda da sombra
        // mais longe do quadrado é a que aparece inteira.
        f32 best = 0;
        std::vector<f32> dark(on.width, 0.0f);
        for (u32 x = 0; x < on.width; ++x) {
            f32 s = 0;
            for (u32 y = on.height / 2 - 4; y < on.height / 2 + 4; ++y) {
                const f32 b = luma(off.at(x, y));
                s += b > 12 ? std::clamp((b - luma(on.at(x, y))) / b, 0.0f, 1.0f) : 0.0f;
            }
            dark[x] = s / 8.0f;
            best = std::max(best, dark[x]);
        }
        if (best < 0.2f) return 0.0f;
        u32 transition = 0;
        for (u32 x = 0; x < on.width; ++x) transition += dark[x] > 0.1f * best && dark[x] < 0.9f * best;
        std::printf("    quadrado a z=%.2f: escurecimento max %.2f, transicao %u px\n", z, best, transition);
        return static_cast<f32>(transition);
    };
    const f32 nearW = width(0.15f, "scene3d_sombra_pcss_perto.png");
    const f32 farW = width(1.0f, "scene3d_sombra_pcss_longe.png");
    AUREA_CHECK(nearW > 0.0f);
    AUREA_CHECK(farW > nearW * 2.0f);
}

// Estabilidade: um objeto se mexe em passos menores que um texel do mapa;
// a sombra de OUTRO objeto, parado, não "nada" (antes o ajuste seguia a
// caixa da cena e a grade inteira andava junto).
AUREA_TEST(Gpu, Scene3DShadowStableWhenAnotherObjectMoves) {
    AUREA_REQUIRE_GPU();
    Scene3DRig rig(640, 360);
    current_comp(rig.e)->environment().intensity = 0.1f;
    (void)import_quads(rig, "estavel_parede", {{0, 0, 0, 1.6f}, {-0.8f, 0, 0.5f, 0.3f}}, 100);
    const u64 mover = import_quads(rig, "estavel_movel", {{0.8f, 0, 0.5f, 0.3f}}, 100);
    (void)add_shadow_light(rig, Vec3{10, 30, 0});
    Layer* m = current_comp(rig.e)->layer(LayerId::unpack(mover));
    AUREA_CHECK(m != nullptr);
    if (!m) return;
    const Vec3 base = m->transform.position;
    const Image8 ref = rig.capture(640);
    u32 worst = 0;
    for (f32 dx : {0.013f, 0.029f, 0.041f, 0.067f, 0.083f}) {
        m->transform.position = Vec3{base.x + dx, base.y + dx * 0.5f, base.z};
        rig.e.request_render();
        const Image8 img = rig.capture(640);
        if (img.rgba.size() != ref.rgba.size()) { AUREA_CHECK(false); return; }
        // Metade esquerda: a parede e a sombra do objeto parado.
        u32 w = 0;
        for (u32 y = 0; y < ref.height; ++y) for (u32 x = 0; x < ref.width * 2 / 5; ++x)
            for (int c = 0; c < 3; ++c) w = std::max<u32>(w, static_cast<u32>(std::abs(img.at(x, y)[c] - ref.at(x, y)[c])));
        worst = std::max(worst, w);
    }
    std::printf("    sombra parada: maior diferenca %u (0..255) com o outro objeto andando\n", worst);
    AUREA_CHECK(worst <= 2);
}

// Luz pontual padrão (8 cd, posição e alcance do add_light) ilumina de
// verdade: a escala física (altura do quadro = 2 m) faz 1/d² dar ~2 de
// irradiância — antes, 8/d² com d em px (~1000) era preto.
AUREA_TEST(Gpu, Scene3DPointLightDefaultIntensityIsVisible) {
    AUREA_REQUIRE_GPU();
    Scene3DRig rig(480, 270);
    current_comp(rig.e)->environment().intensity = 0.0f;
    (void)import_quads(rig, "ponto", {{0, 0, 0, 1.2f}}, 100, false);
    const auto light = rig.e.add_light(1);
    AUREA_CHECK(light.ok());
    const Image8 img = rig.capture(480);
    f64 sum = 0;
    u32 n = 0, saturated = 0;
    for (u32 y = img.height / 2 - 20; y < img.height / 2 + 20; ++y) for (u32 x = img.width / 2 - 20; x < img.width / 2 + 20; ++x) {
        sum += luma(img.at(x, y));
        saturated += img.at(x, y)[0] >= 250;
        ++n;
    }
    const f64 mean = n ? sum / n : 0.0;
    std::printf("    luz pontual padrao: brilho medio da parede %.1f, saturados %u/%u\n", mean, saturated, n);
    AUREA_CHECK(mean > 40.0);
    AUREA_CHECK(saturated * 2 < n);
    (void)write_png("scene3d_luz_pontual_padrao.png", img);
}

AUREA_TEST(Gpu, Scene3DMirroredNormalMapMatchesBakedReflection) {
    AUREA_REQUIRE_GPU();
    auto capture = [&](bool baked) {
        Scene3DRig rig(320, 180);
        ModelImport mi;
        mi.path = std::string(AUREA_TEST_DATA_DIR) + (baked ? "/mirrored-normal-reference.gltf" : "/mirrored-normal.gltf");
        const auto id = rig.e.import_model(mi);
        AUREA_CHECK(id.ok());
        if (!id.ok()) return Image8{};
        auto* layer = current_comp(rig.e)->layer(LayerId::unpack(*id));
        layer->model.castShadows = false;
        if (!baked) layer->transform.scale.y = -1;
        return rig.capture(320);
    };
    const Image8 reflected = capture(false), baked = capture(true);
    AUREA_CHECK(coverage(reflected) > 0.1f);
    AUREA_CHECK_EQ(reflected.rgba.size(), baked.rgba.size());
    if (reflected.rgba.size() != baked.rgba.size() || reflected.rgba.empty()) return;
    f64 error = 0;
    for (usize i = 0; i < reflected.rgba.size(); ++i) error += std::abs(reflected.rgba[i] - baked.rgba[i]);
    error /= reflected.rgba.size();
    std::printf("    mirrored normal map/reference mean error %.4f\n", error);
    AUREA_CHECK(error < 0.1);
}

AUREA_TEST(Gpu, Scene3DMirroredTransformsPreserveAuthoredFrontFaces) {
    AUREA_REQUIRE_GPU();
    for (bool facing : {true, false}) {
        Scene3DRig rig(320, 180);
        ModelImport mi;
        mi.path = write_triangle_gltf(facing, 1, 0, 0);
        const auto imported = rig.e.import_model(mi);
        const auto parentId = rig.e.add_null(false);
        AUREA_CHECK(imported.ok() && parentId.ok());
        if (!imported.ok() || !parentId.ok()) continue;
        auto layer = [&](u64 id) { return current_comp(rig.e)->layer(LayerId::unpack(id)); };
        auto check = [&](const Image8& img) {
            const f32 cov = coverage(img);
            if (facing) AUREA_CHECK(cov > 0.03f);
            else AUREA_CHECK_NEAR(cov, 0.0f, 1e-6f);
        };
        check(rig.capture(320));
        layer(*imported)->transform.scale.y = -1;
        const Image8 mirrored = rig.capture(320);
        check(mirrored);
        const std::string path = std::string(std::getenv("TEMP") ? std::getenv("TEMP") : ".") + "/aurea_mirrored_model.aurea";
        AUREA_CHECK(rig.e.save_project(path.c_str()).ok());
        AUREA_CHECK(rig.e.load_project(path.c_str()).ok());
        AUREA_CHECK(max_diff(mirrored, rig.capture(320)) <= 2);
        std::remove(path.c_str());
        // Move the reflection to the parent, then reflect both (positive
        // determinant). All three retain the original front/back semantics.
        layer(*imported)->parent = LayerId::unpack(*parentId);
        layer(*imported)->transform.scale.y = 1;
        layer(*parentId)->transform.position = Vec3{0, 180, 0};
        layer(*parentId)->transform.anchor = Vec3{0, 0, 0};
        layer(*parentId)->transform.scale = Vec3{1, -1, 1};
        check(rig.capture(320));
        layer(*imported)->transform.scale.y = -1;
        check(rig.capture(320));
    }
}

AUREA_TEST(Gpu, CameraParentScaleCannotShearAnimatedView) {
    AUREA_REQUIRE_GPU();
    Scene3DRig rig(320, 180);
    auto shapeId = rig.e.add_shape(0);
    AUREA_CHECK(shapeId.ok());
    if (!shapeId.ok()) return;
    const u64 parented = add_test_camera(rig.e, Vec3{0, 0, 0}, kDefaultFov180);
    const u64 reference = add_test_camera(rig.e, Vec3{160, 90, -216}, kDefaultFov180);
    auto nullId = rig.e.add_null(false);
    AUREA_CHECK(nullId.ok());
    if (!nullId.ok()) return;
    auto layer = [&](u64 id) { return current_comp(rig.e)->layer(LayerId::unpack(id)); };
    Layer* shape = layer(*shapeId);
    shape->threeD = true;
    shape->shape.bounds = Rect{0, 0, 100, 50};
    shape->shape.cornerRadius = 0;
    shape->shape.strokeWidth = 0;
    shape->shape.filled = true;
    shape->shape.fillColor = Vec4{0.2f, 0.6f, 1, 1};
    shape->transform.position = Vec3{160, 90, 0};
    shape->transform.anchor = Vec3{50, 25, 0};
    shape->transform.scale = Vec3{1, 1, 1};
    Layer* parent = layer(*nullId);
    parent->threeD = true;
    parent->transform.position = Vec3{160, 90, -216};
    parent->transform.anchor = Vec3{0, 0, 0};
    parent->transform.scale = Vec3{2, 1, 1};
    layer(parented)->parent = LayerId::unpack(*nullId);
    auto& roll = layer(parented)->tracks.get_or_create(TrackProperty::RotationZ);
    roll.set(FrameIndex{0}, 0);
    roll.set(FrameIndex{60}, 90);
    Image8 saved;
    for (i64 frame : {i64{0}, i64{30}, i64{60}, i64{15}, i64{30}}) {
        seek_frame(rig.e, frame);
        layer(reference)->camera.active = false;
        layer(parented)->camera.active = true;
        const Image8 actual = rig.capture(320);
        AUREA_CHECK(coverage(actual) > 0.04f);
        const f32 angle = layer(parented)->tracks.find(TrackProperty::RotationZ)->value_or(FrameIndex{frame}, 0) * kDeg2Rad;
        // The parent's nonuniform scale changes the transformed up vector,
        // but a rigid camera still has perpendicular right/up/forward axes.
        layer(reference)->transform.rotation.z = std::atan2(2 * std::sin(angle), std::cos(angle)) / kDeg2Rad;
        layer(reference)->camera.active = true;
        layer(parented)->camera.active = false;
        const Image8 expected = rig.capture(320);
        f64 error = 0;
        AUREA_CHECK_EQ(actual.rgba.size(), expected.rgba.size());
        for (usize i = 0; i < actual.rgba.size() && i < expected.rgba.size(); ++i)
            error += std::abs(actual.rgba[i] - expected.rgba[i]);
        error /= std::max<usize>(1, actual.rgba.size());
        std::printf("    camera parent scale frame %lld: rendered mean error %.4f\n", static_cast<long long>(frame), error);
        AUREA_CHECK(error < 0.15);
        saved = actual;
    }
    layer(reference)->camera.active = false;
    layer(parented)->camera.active = true;
    const std::string path = std::string(std::getenv("TEMP") ? std::getenv("TEMP") : ".") + "/aurea_camera_parent_scale.aurea";
    AUREA_CHECK(rig.e.save_project(path.c_str()).ok());
    AUREA_CHECK(rig.e.load_project(path.c_str()).ok());
    seek_frame(rig.e, 30);
    AUREA_CHECK(max_diff(saved, rig.capture(320)) <= 2);
    std::remove(path.c_str());
}

AUREA_TEST(Gpu, ParticlesChildOfAnimated3DNullFollowIt) {
    AUREA_REQUIRE_GPU();
    // Filha de um Null 3D que anda em X e se afasta em Z: o emissor vai junto
    // (posição na tela e tamanho pela perspectiva).
    Scene3DRig rig(320, 180);
    const u64 pid = measuring_particles(rig.e, 20.0f, 30.0f, 5.0f);
    auto n = rig.e.add_null(true);
    AUREA_CHECK(n.ok());
    if (!n.ok()) return;
    set_parent(rig.e, pid, *n);
    Layer* nl = current_comp(rig.e)->layer(LayerId::unpack(*n));
    Track& px = nl->tracks.get_or_create(TrackProperty::PositionX);
    Track& pz = nl->tracks.get_or_create(TrackProperty::PositionZ);
    px.set(FrameIndex{0}, 100.0f);
    px.set(FrameIndex{30}, 220.0f);
    pz.set(FrameIndex{0}, 0.0f);
    pz.set(FrameIndex{30}, 216.0f);
    seek_frame(rig.e, 0);
    const Box8 b0 = lit_box(rig.capture(320));
    seek_frame(rig.e, 30);
    const Box8 b30 = lit_box(rig.capture(320));
    std::printf("    filha do Null 3D: q0 x %.1f larg %u; q30 x %.1f larg %u\n", box_cx(b0), b0.w(), box_cx(b30), b30.w());
    // q0: x 100, 20 px. q30: x 220 a 2x a distância = 160 + 60/2 = 190, 10 px.
    AUREA_CHECK(std::fabs(box_cx(b0) - 100.0f) < 3.0f);
    AUREA_CHECK(b0.w() >= 19 && b0.w() <= 22);
    AUREA_CHECK(std::fabs(box_cx(b30) - 190.0f) < 3.0f);
    AUREA_CHECK(b30.w() >= 9 && b30.w() <= 12);
}

AUREA_TEST(Gpu, ParticlesWorldSpaceAllFollowAnimatedNull) {
    AUREA_REQUIRE_GPU();
    for (bool threeD : {false, true}) {
        Scene3DRig rig(320, 180);
        const u64 pid = measuring_particles(rig.e, 12.f, 30.f, 5.f);
        auto n = rig.e.add_null(threeD);
        AUREA_CHECK(n.ok());
        if (!n.ok()) continue;
        set_parent(rig.e, pid, *n);
        auto* comp = current_comp(rig.e);
        auto* particles = comp->layer(LayerId::unpack(pid));
        particles->particles.emitterSpace = 1;
        auto* parent = comp->layer(LayerId::unpack(*n));
        parent->transform.position = {220, 90, threeD ? 60.f : 0.f};
        seek_frame(rig.e, 60);
        const auto expected = rig.capture(320);
        auto& x = parent->tracks.get_or_create(TrackProperty::PositionX);
        x.set(FrameIndex{0}, 70.f); x.set(FrameIndex{60}, 220.f);
        auto& z = parent->tracks.get_or_create(TrackProperty::PositionZ);
        z.set(FrameIndex{0}, 0.f); z.set(FrameIndex{60}, threeD ? 60.f : 0.f);
        const auto actual = rig.capture(320);
        AUREA_CHECK(lit_box(actual).w() >= 5);
        AUREA_CHECK(max_diff(expected, actual) <= 2);
        seek_frame(rig.e, 10); (void)rig.capture(320); seek_frame(rig.e, 60);
        AUREA_CHECK(max_diff(actual, rig.capture(320)) <= 2);
    }
}

AUREA_TEST(Gpu, ParticlesWorldSpaceStayWhereBornLocalSpaceIsDragged) {
    AUREA_REQUIRE_GPU();
    // A camada anda de x 60 a 260 em 2 s. Local: todas as vivas andam com
    // ela (um bloco só). Mundo: cada uma fica onde nasceu (um rastro).
    auto run = [&](bool world, bool threeD) {
        Scene3DRig rig(320, 180);
        const u64 pid = measuring_particles(rig.e, 6.0f, 30.0f, 3.0f);
        Layer* l = current_comp(rig.e)->layer(LayerId::unpack(pid));
        l->threeD = threeD;
        l->particles.emitterSpace = world ? 1u : 0u;
        Track& px = l->tracks.get_or_create(TrackProperty::PositionX);
        px.set(FrameIndex{0}, 60.0f);
        px.set(FrameIndex{60}, 260.0f);
        seek_frame(rig.e, 60);
        return lit_box(rig.capture(320));
    };
    const Box8 local2 = run(false, false), world2 = run(true, false);
    const Box8 local3 = run(false, true), world3 = run(true, true);
    std::printf("    espaco local/mundo: 2D %u / %u px (x %.1f / %.1f); 3D %u / %u px\n", local2.w(), world2.w(),
                box_cx(local2), box_cx(world2), local3.w(), world3.w());
    AUREA_CHECK(local2.w() <= 8 && std::fabs(box_cx(local2) - 260.0f) < 2.0f);
    AUREA_CHECK(world2.w() >= 190 && world2.x1 >= 258 && world2.x0 <= 63);
    AUREA_CHECK(local3.w() <= 8);
    AUREA_CHECK(world3.w() >= 190);
}

AUREA_TEST(Gpu, ParticlesAnimatedEmissionKeepsBornParticles) {
    AUREA_REQUIRE_GPU();
    // Jato para a direita a 60 px/s. Em 1 s a direção vira para a esquerda
    // (ou a taxa vai a zero): quem nasceu antes continua EXATAMENTE onde
    // estaria sem o keyframe; só quem nasce depois muda.
    enum Mode { Still, Direction, Rate };
    auto run = [&](Mode mode) {
        Scene3DRig rig(320, 180);
        const u64 pid = measuring_particles(rig.e, 6.0f, 20.0f, 3.0f);
        current_comp(rig.e)->layer(LayerId::unpack(pid))->particles.speed = 60.0f;
        if (mode == Direction) {
            particle_key(rig.e, pid, ParticleParam::Direction, 30, 0.0f);
            particle_key(rig.e, pid, ParticleParam::Direction, 31, 180.0f);
        }
        if (mode == Rate) {
            particle_key(rig.e, pid, ParticleParam::Rate, 30, 20.0f);
            particle_key(rig.e, pid, ParticleParam::Rate, 31, 0.0f);
        }
        seek_frame(rig.e, 60);
        return rig.capture(320);
    };
    const Image8 still = run(Still), dir = run(Direction), rate = run(Rate);
    // Nascidas antes de 1 s estão em x 220..280 (as de depois, em 160..220).
    auto regionDiff = [&](const Image8& a, const Image8& b) {
        u32 w = 0;
        for (u32 y = 80; y <= 100; ++y)
            for (u32 x = 226; x <= 274; ++x)
                for (int c = 0; c < 3; ++c) w = std::max<u32>(w, static_cast<u32>(std::abs(a.at(x, y)[c] - b.at(x, y)[c])));
        return w;
    };
    const u32 dDir = regionDiff(still, dir), dRate = regionDiff(still, rate);
    const u32 oldLit = count_where(still, 226, 80, 274, 100, is_lit);
    const u32 leftDir = count_where(dir, 100, 80, 154, 100, is_lit), leftStill = count_where(still, 100, 80, 154, 100, is_lit);
    const u32 newRate = count_where(rate, 166, 80, 214, 100, is_lit), newStill = count_where(still, 166, 80, 214, 100, is_lit);
    std::printf("    emissao animada: nascidas antes (%u px acesos) dif direcao %u, taxa %u; esquerda %u (parado %u); "
                "novas com taxa 0: %u (parado %u)\n", oldLit, dDir, dRate, leftDir, leftStill, newRate, newStill);
    AUREA_CHECK(oldLit > 50u);
    AUREA_CHECK_EQ(dDir, 0u);
    AUREA_CHECK_EQ(dRate, 0u);
    AUREA_CHECK(leftDir > 50u && leftStill == 0u);
    AUREA_CHECK(newRate == 0u && newStill > 50u);
}

AUREA_TEST(Gpu, ParticlesMotionBlurSpreadsAlongMotionAndExportMatchesFullPreview) {
    AUREA_REQUIRE_GPU();
    // Uma partícula a 600 px/s para a direita. Com o desfoque (180°), ela
    // vira um traço de ~10 px NA DIREÇÃO do movimento; a altura não muda.
    auto run = [&](bool threeD, bool blur) {
        Scene3DRig rig(320, 180);
        const u64 pid = measuring_particles(rig.e, 4.0f, 0.1f, 5.0f);
        Layer* l = current_comp(rig.e)->layer(LayerId::unpack(pid));
        l->threeD = threeD;
        l->particles.speed = 600.0f;
        l->particles.emitterOffset = Vec2{-140.0f, 0.0f};
        if (blur) AUREA_CHECK(rig.e.set_motion_blur(pid, true));
        seek_frame(rig.e, 10);
        return lit_box(rig.capture(320));
    };
    const Box8 s2 = run(false, false), b2 = run(false, true), s3 = run(true, false), b3 = run(true, true);
    std::printf("    desfoque: 2D %ux%u em x %.1f -> %ux%u; 3D %ux%u -> %ux%u\n", s2.w(), s2.h(), box_cx(s2), b2.w(), b2.h(),
                s3.w(), s3.h(), b3.w(), b3.h());
    AUREA_CHECK(std::fabs(box_cx(s2) - 220.0f) < 2.0f);
    AUREA_CHECK(b2.w() >= s2.w() + 6 && b2.w() <= s2.w() + 12);
    AUREA_CHECK(b2.h() + 1 >= s2.h() && b2.h() <= s2.h() + 1);
    AUREA_CHECK(b3.w() >= s3.w() + 6 && b3.w() <= s3.w() + 12);
    AUREA_CHECK(b3.h() + 1 >= s3.h() && b3.h() <= s3.h() + 1);

    // Export (qualidade final) = prévia com as mesmas amostras e qualidade cheia.
    auto frames = [&](bool threeD, f32& worst, f32& lit) {
        Scene sc(320, 180);
        const LayerId id = sc.comp->add_layer(LayerKind::ParticleSystem, "particulas");
        Layer* l = sc.comp->layer(id);
        l->transform.anchor = Vec3{160, 90, 0};
        l->transform.position = Vec3{160, 90, 0};
        l->threeD = threeD;
        l->motionBlur = true;
        ParticleData& p = l->particles;
        p = ParticleData{};
        p.emitterType = static_cast<u32>(ParticleEmitter::Point);
        p.rate = 30; p.lifetime = 2; p.lifeRandom = 0; p.speed = 300; p.spread = 40; p.direction = 0;
        p.gravity = Vec3{0, -200, 0}; p.trailLength = 0;
        p.emitterOffset = Vec2{-100, 0};
        p.particleType = static_cast<u32>(ParticleShape::Circle);
        MotionBlurSettings& mb = sc.comp->motion_blur();
        mb.enabled = true;
        mb.samples = 16;
        mb.previewSamples = 16;
        const FloatImage prev = sc.render(FrameIndex{20}, 1, false);
        const FloatImage fin = sc.render(FrameIndex{20}, 1, true);
        worst = 0.0f;
        for (usize i = 0; i < prev.px.size() && i < fin.px.size(); ++i) worst = std::max(worst, std::fabs(prev.px[i] - fin.px[i]));
        lit = 0.0f;
        for (usize i = 0; i < fin.px.size(); i += 4) lit += (fin.px[i] + fin.px[i + 1] + fin.px[i + 2]) > 0.05f ? 1.0f : 0.0f;
    };
    f32 w2 = 0, w3 = 0, lit2 = 0, lit3 = 0;
    frames(false, w2, lit2);
    frames(true, w3, lit3);
    std::printf("    export x previa cheia: 2D dif %.6f (%.0f px), 3D dif %.6f (%.0f px)\n", w2, lit2, w3, lit3);
    AUREA_CHECK(lit2 > 100.0f && lit3 > 100.0f);
    AUREA_CHECK(w2 <= 1e-3f);
    AUREA_CHECK(w3 <= 1e-3f);
}

namespace {
/// Cena com tudo ligado: câmera animada, Null 3D animado com as partículas
/// filhas (3D, espaço mundo, taxa e velocidade animadas, desfoque), um modelo
/// e um plano.
void build_everything_on(Engine& e) {
    const u64 pid = measuring_particles(e, 6.0f, 60.0f, 2.0f);
    ModelImport mi;
    mi.path = write_triangle_gltf(true, 1.0f, 0.0f, 0.0f);
    AUREA_CHECK(e.import_model(mi).ok());
    auto s = e.add_shape(0);
    auto n = e.add_null(true);
    AUREA_CHECK(s.ok() && n.ok());
    if (!s.ok() || !n.ok()) return;
    const u64 cid = add_test_camera(e, Vec3{160, 90, -216}, kDefaultFov180);
    set_parent(e, pid, *n);
    Composition* comp = current_comp(e);
    Layer* sh = comp->layer(LayerId::unpack(*s));
    sh->shape.fillColor = Vec4{0, 0.3f, 1, 1};
    sh->transform.position = Vec3{230, 60, 40};
    sh->threeD = true;
    Layer* nl = comp->layer(LayerId::unpack(*n));
    Track& nx = nl->tracks.get_or_create(TrackProperty::PositionX);
    nx.set(FrameIndex{0}, 90.0f);
    nx.set(FrameIndex{120}, 230.0f);
    Track& nry = nl->tracks.get_or_create(TrackProperty::RotationY);
    nry.set(FrameIndex{0}, 0.0f);
    nry.set(FrameIndex{120}, 40.0f);
    Layer* cl = comp->layer(LayerId::unpack(cid));
    Track& cz = cl->tracks.get_or_create(TrackProperty::PositionZ);
    cz.set(FrameIndex{0}, -216.0f);
    cz.set(FrameIndex{150}, -300.0f);
    Layer* pl = comp->layer(LayerId::unpack(pid));
    pl->threeD = true;
    pl->particles.emitterSpace = 1;
    pl->particles.speed = 120.0f;
    pl->particles.spread = 90.0f;
    pl->particles.direction = -90.0f;
    pl->particles.gravity = Vec3{0, -200, 50};
    pl->particles.emitterType = static_cast<u32>(ParticleEmitter::Sphere);
    pl->particles.emitterRadius = 20.0f;
    particle_key(e, pid, ParticleParam::Rate, 0, 20.0f);
    particle_key(e, pid, ParticleParam::Rate, 90, 120.0f);
    particle_key(e, pid, ParticleParam::Speed, 0, 60.0f);
    particle_key(e, pid, ParticleParam::Speed, 90, 220.0f);
    AUREA_CHECK(e.set_motion_blur(pid, true));
}
} // namespace

AUREA_TEST(Gpu, ParticlesSceneSeekRoundTripIsExactWithEverythingOn) {
    AUREA_REQUIRE_GPU();
    Scene3DRig rig(320, 180);
    build_everything_on(rig.e);
    seek_frame(rig.e, 40);
    const Image8 a = rig.capture(320);
    seek_frame(rig.e, 150);
    (void)rig.capture(320);
    seek_frame(rig.e, 3);
    (void)rig.capture(320);
    seek_frame(rig.e, 40);
    const Image8 b = rig.capture(320);
    const u32 worst = max_diff(a, b);
    std::printf("    cena com tudo ligado: cobertura %.4f; ida e volta diferenca %u\n", coverage(a), worst);
    AUREA_CHECK(coverage(a) > 0.01f);
    AUREA_CHECK_EQ(worst, 0u);
}

AUREA_TEST(Gpu, ParticlesSceneSurvivesSaveReopen) {
    AUREA_REQUIRE_GPU();
    Scene3DRig rig(320, 180);
    build_everything_on(rig.e);
    seek_frame(rig.e, 70);
    const Image8 before = rig.capture(320);
    const std::string path = std::string(std::getenv("TEMP") ? std::getenv("TEMP") : ".") + "/aurea_teste_particulas_cena.aurea";
    AUREA_CHECK(rig.e.save_project(path.c_str()).ok());
    AUREA_CHECK(rig.e.load_project(path.c_str()).ok());
    seek_frame(rig.e, 70);
    const Image8 after = rig.capture(320);
    const u32 worst = max_diff(before, after);
    std::printf("    cena de particulas salva e reaberta: diferenca %u (cobertura %.4f)\n", worst, coverage(before));
    AUREA_CHECK(coverage(before) > 0.01f);
    AUREA_CHECK_EQ(worst, 0u);
    std::remove(path.c_str());
}

// =============================================================================
// Aurea Particular 8.2 (B2): fonte de emissão, textura, malha, curvas, colisão
// esfera/caixa — ligados no render (render/ParticleExtras).
// =============================================================================
namespace {

Layer* particular_layer(Engine& e, u64 id) {
    Composition* c = e.project()->timeline().composition(e.project()->timeline().current());
    return c ? c->layer(LayerId::unpack(id)) : nullptr;
}

void particular_seek(Engine& e, i64 f) {
    Command c;
    c.type = CommandType::PlaybackSeek;
    c.seek.time = tick_at(FrameIndex{f}, 30.0);
    AUREA_CHECK(e.apply_command(c).ok());
}

void particular_set(Engine& e, u64 id, ParticleParam p, f32 v) {
    AUREA_CHECK(e.set_particle_param(id, static_cast<u32>(p), v));
}

/// Partículas PARADAS para medir onde nascem: sem velocidade, forças, rastro
/// nem aux; disco pequeno de borda dura, vida longa, taxa alta.
u64 particular_still(Engine& e, f32 rate = 3000.0f, f32 size = 3.0f) {
    particular_seek(e, 0);
    auto id = e.add_particles(0);
    AUREA_CHECK(id.ok());
    if (!id.ok()) return 0;
    using PP = ParticleParam;
    for (PP p : {PP::Speed, PP::GravityX, PP::GravityY, PP::Drag, PP::WindX, PP::WindY, PP::Turbulence, PP::Vortex,
                 PP::Attractor, PP::TrailLength, PP::AuxCount, PP::LifeRandom, PP::ParticleType, PP::Softness,
                 PP::Rotation, PP::RotationRandom, PP::Spin}) {
        particular_set(e, *id, p, 0.0f);
    }
    particular_set(e, *id, PP::StartSize, size);
    particular_set(e, *id, PP::EndSize, size);
    particular_set(e, *id, PP::StartOpacity, 1.0f);
    particular_set(e, *id, PP::EndOpacity, 1.0f);
    particular_set(e, *id, PP::Lifetime, 20.0f);
    particular_set(e, *id, PP::Rate, rate);
    particular_set(e, *id, PP::MaxParticles, 100000.0f);
    return *id;
}

/// Fração dos pixels acesos que caem dentro de `b` (com folga `pad`).
f32 lit_inside(const Image8& img, const Box8& b, i32 pad) {
    u32 in = 0, all = 0;
    for (u32 y = 0; y < img.height; ++y) {
        for (u32 x = 0; x < img.width; ++x) {
            const u8* p = img.at(x, y);
            if (p[0] <= 8 && p[1] <= 8 && p[2] <= 8) continue;
            ++all;
            const i32 xi = static_cast<i32>(x), yi = static_cast<i32>(y);
            if (xi >= static_cast<i32>(b.x0) - pad && xi <= static_cast<i32>(b.x1) + pad && yi >= static_cast<i32>(b.y0) - pad
                && yi <= static_cast<i32>(b.y1) + pad) ++in;
        }
    }
    return all ? static_cast<f32>(in) / static_cast<f32>(all) : 0.0f;
}

/// Soma dos canais nos pixels acesos (média de cor das partículas).
Vec3 lit_mean(const Image8& img) {
    f64 r = 0, g = 0, b = 0;
    u32 n = 0;
    for (u32 y = 0; y < img.height; ++y) {
        for (u32 x = 0; x < img.width; ++x) {
            const u8* p = img.at(x, y);
            if (p[0] <= 8 && p[1] <= 8 && p[2] <= 8) continue;
            r += p[0]; g += p[1]; b += p[2]; ++n;
        }
    }
    const f64 k = n ? 1.0 / n : 0.0;
    return Vec3{static_cast<f32>(r * k), static_cast<f32>(g * k), static_cast<f32>(b * k)};
}

/// Triângulo glTF de teste importado; devolve a camada (0 = falhou).
u64 particular_triangle(Engine& e) {
    ModelImport mi;
    mi.path = write_triangle_gltf(true, 1.0f, 0.0f, 0.0f);
    auto r = e.import_model(mi);
    AUREA_CHECK(r.ok());
    return r.ok() ? *r : 0;
}

} // namespace

AUREA_TEST(Gpu, ParticularStaticCacheKeepsTheKey) {
    // StaticCache::put lia `data->key` DEPOIS do move (lado direito da
    // atribuição roda primeiro): qualquer fonte de emissão derrubava o render.
    particles::StaticCache cache;
    auto d = std::make_shared<particles::StaticData>();
    d->key = 42;
    d->points.push_back(Vec4{1, 2, 0, 0});
    cache.put(d, 1);
    const auto back = cache.find(42, 2);
    AUREA_CHECK(back && back->points.size() == 1);
    AUREA_CHECK_EQ(cache.builds(), 1u);
}

AUREA_TEST(Gpu, ParticularEmitsFromTextImageAndShapeLayers) {
    AUREA_REQUIRE_GPU();
    // (a) Emissor de camada/texto: as partículas nascem SÓ onde a fonte tem
    // pixel. A fonte fica fora do centro (onde a caixa do emissor acenderia).
    const char* names[3] = {"texto", "imagem", "forma"};
    for (int kind = 0; kind < 3; ++kind) {
        Scene3DRig rig(320, 180);
        auto make = [&]() -> Result<u64> {
            if (kind == 0) return rig.e.add_text("AUREA");
            if (kind == 2) return rig.e.add_shape(10);
            // Metade esquerda opaca, direita transparente: a borda do alfa decide.
            std::vector<u8> px(80 * 80 * 4, 0);
            for (u32 y = 0; y < 80; ++y) for (u32 x = 0; x < 40; ++x) {
                u8* q = &px[(y * 80 + x) * 4];
                q[0] = q[1] = q[2] = q[3] = 255;
            }
            return rig.e.import_image(px.data(), 80, 80, "meia");
        };
        const Result<u64> src = make();
        if (!src.ok()) {
            std::printf("    %s: fonte indisponivel no host, pulado\n", names[kind]);
            AUREA_CHECK(kind == 0);
            continue;
        }
        Layer* sl = particular_layer(rig.e, *src);
        AUREA_CHECK(sl != nullptr);
        if (!sl) continue;
        sl->transform.position.x = 90.0f;
        particular_seek(rig.e, 30);
        const Box8 srcBox = lit_box(rig.capture(320));
        sl->visible = false;
        const u64 id = particular_still(rig.e);
        particular_set(rig.e, id, ParticleParam::EmitterType,
                       static_cast<f32>(kind == 0 ? ParticleEmitter::Text : ParticleEmitter::Layer));
        particular_seek(rig.e, 30);
        const f32 before = lit_inside(rig.capture(320), srcBox, 3);   // sem fonte: a caixa do emissor
        AUREA_CHECK(rig.e.set_particle_source(id, *src));
        const Image8 img = rig.capture(320);
        const f32 in = lit_inside(img, srcBox, 3);
        std::printf("    %s: caixa da fonte %ux%u em x %u..%u; dentro dela: sem fonte %.3f -> com fonte %.3f (cobertura %.4f)\n",
                    names[kind], srcBox.w(), srcBox.h(), srcBox.x0, srcBox.x1, before, in, coverage(img));
        AUREA_CHECK(coverage(img) > 0.002f);
        AUREA_CHECK(in > 0.97f);
        AUREA_CHECK(before < 0.5f);
    }
}

AUREA_TEST(Gpu, ParticularEmitsAlongAMaskPath) {
    AUREA_REQUIRE_GPU();
    // (b) Emissor de caminho: a 1ª máscara da camada. Nasce NA linha — o
    // miolo do losango fica escuro.
    Scene3DRig rig(320, 180);
    auto src = rig.e.add_shape(10);
    AUREA_CHECK(src.ok());
    if (!src.ok()) return;
    Layer* sl = particular_layer(rig.e, *src);
    const f32 w = sl->shape.bounds.w, h = sl->shape.bounds.h;
    const f32 cx = w * 0.5f, cy = h * 0.5f, r = std::min(w, h) * 0.4f;
    const f32 pts[4 * 6] = {cx - r, cy, 0, 0, 0, 0, cx, cy - r, 0, 0, 0, 0, cx + r, cy, 0, 0, 0, 0, cx, cy + r, 0, 0, 0, 0};
    AUREA_CHECK(rig.e.add_mask(*src, pts, 4, true) >= 0);
    particular_seek(rig.e, 30);
    const Box8 pathBox = lit_box(rig.capture(320));
    sl->visible = false;
    const u64 id = particular_still(rig.e, 3000.0f, 2.0f);
    particular_set(rig.e, id, ParticleParam::EmitterType, static_cast<f32>(ParticleEmitter::Path));
    AUREA_CHECK(rig.e.set_particle_source(id, *src));
    particular_seek(rig.e, 30);
    const Image8 img = rig.capture(320);
    // Miolo: o quadrado central com 40% do losango (longe da linha).
    const u32 mx = (pathBox.x0 + pathBox.x1) / 2, my = (pathBox.y0 + pathBox.y1) / 2, q = pathBox.w() / 5;
    Box8 core;
    core.x0 = mx - q / 2; core.x1 = mx + q / 2; core.y0 = my - q / 2; core.y1 = my + q / 2;
    const f32 in = lit_inside(img, pathBox, 3), mid = lit_inside(img, core, 0);
    std::printf("    caminho: losango %ux%u; dentro %.3f, no miolo %.4f (cobertura %.4f)\n", pathBox.w(), pathBox.h(), in, mid,
                coverage(img));
    AUREA_CHECK(coverage(img) > 0.001f);
    AUREA_CHECK(in > 0.97f);
    AUREA_CHECK(mid < 0.01f);
}

AUREA_TEST(Gpu, ParticularEmitsFromA3DModel) {
    AUREA_REQUIRE_GPU();
    // (c) Emissor de malha: a superfície do modelo (triângulo glTF de teste,
    // gerado aqui — não há modelo em tests/data), projetada pela câmera.
    Scene3DRig rig(320, 180);
    const u64 model = particular_triangle(rig.e);
    if (!model) return;
    particular_seek(rig.e, 30);
    const Box8 triBox = lit_box(rig.capture(320));
    Layer* ml = particular_layer(rig.e, model);
    AUREA_CHECK(ml && ml->kind == LayerKind::Model3D);
    if (!ml) return;
    ml->visible = false;
    const u64 id = particular_still(rig.e);
    particular_set(rig.e, id, ParticleParam::EmitterType, static_cast<f32>(ParticleEmitter::Mesh));
    AUREA_CHECK(rig.e.set_particle_source(id, model));
    particular_seek(rig.e, 30);
    const Image8 img = rig.capture(320);
    const f32 in = lit_inside(img, triBox, 3);
    // Superfície de um triângulo: o canto de cima da caixa (fora dele) fica escuro.
    Box8 corner;
    corner.x0 = triBox.x0; corner.x1 = triBox.x0 + triBox.w() / 5; corner.y0 = triBox.y0; corner.y1 = triBox.y0 + triBox.h() / 5;
    const f32 inCorner = lit_inside(img, corner, 0);
    std::printf("    malha: triangulo %ux%u; dentro %.3f, canto fora do triangulo %.4f (cobertura %.4f)\n", triBox.w(), triBox.h(),
                in, inCorner, coverage(img));
    AUREA_CHECK(coverage(img) > 0.002f);
    AUREA_CHECK(in > 0.95f);
    AUREA_CHECK(inCorner < 0.02f);
}

AUREA_TEST(Gpu, ParticularTextureParticleDrawsTheImage) {
    AUREA_REQUIRE_GPU();
    // (d) Partícula de textura: a imagem (verde) tingida pela cor da
    // partícula (laranja claro) sai verde; o disco sai laranja.
    Scene3DRig rig(320, 180);
    std::vector<u8> px(32 * 32 * 4);
    for (usize i = 0; i < px.size(); i += 4) { px[i] = 0; px[i + 1] = 255; px[i + 2] = 0; px[i + 3] = 255; }
    auto img = rig.e.import_image(px.data(), 32, 32, "verde");
    AUREA_CHECK(img.ok());
    if (!img.ok()) return;
    particular_layer(rig.e, *img)->visible = false;
    const u64 id = particular_still(rig.e, 200.0f, 14.0f);
    particular_set(rig.e, id, ParticleParam::EmitterType, static_cast<f32>(ParticleEmitter::Box));
    particular_set(rig.e, id, ParticleParam::EmitterWidth, 260.0f);
    particular_set(rig.e, id, ParticleParam::EmitterHeight, 140.0f);
    particular_seek(rig.e, 30);
    const Vec3 disc = lit_mean(rig.capture(320));
    particular_set(rig.e, id, ParticleParam::ParticleType, static_cast<f32>(ParticleShape::Texture));
    AUREA_CHECK(rig.e.set_particle_texture(id, *img));
    const Image8 shot = rig.capture(320);
    const Vec3 tex = lit_mean(shot);
    // Quadrado cheio (a imagem é opaca): cobre mais que o disco do mesmo tamanho.
    std::printf("    textura: disco rgb %.0f %.0f %.0f -> textura %.0f %.0f %.0f (cobertura %.4f)\n", disc.x, disc.y, disc.z, tex.x,
                tex.y, tex.z, coverage(shot));
    AUREA_CHECK(disc.x > disc.z * 1.5f);
    AUREA_CHECK(tex.y > tex.x * 4.0f && tex.y > tex.z * 4.0f);
    AUREA_CHECK(coverage(shot) > 0.01f);
}

AUREA_TEST(Gpu, ParticularMeshParticleDraws) {
    AUREA_REQUIRE_GPU();
    // (e) Partícula de malha: o triângulo instanciado em cada partícula, com
    // profundidade; a luz simplificada muda o sombreado.
    Scene3DRig rig(320, 180);
    const u64 model = particular_triangle(rig.e);
    if (!model) return;
    particular_layer(rig.e, model)->visible = false;
    const u64 id = particular_still(rig.e, 150.0f, 24.0f);
    particular_set(rig.e, id, ParticleParam::EmitterType, static_cast<f32>(ParticleEmitter::Box));
    particular_set(rig.e, id, ParticleParam::EmitterWidth, 260.0f);
    particular_set(rig.e, id, ParticleParam::EmitterHeight, 140.0f);
    particular_set(rig.e, id, ParticleParam::RotationRandom, 180.0f);
    particular_seek(rig.e, 30);
    const Image8 disc = rig.capture(320);
    particular_set(rig.e, id, ParticleParam::ParticleType, static_cast<f32>(ParticleShape::Mesh));
    AUREA_CHECK(rig.e.set_particle_mesh(id, model));
    const Image8 lit = rig.capture(320);
    particular_set(rig.e, id, ParticleParam::MeshLit, 0.0f);
    const Image8 flat = rig.capture(320);
    const Vec3 m = lit_mean(flat);
    std::printf("    malha: cobertura disco %.4f -> malha %.4f; iluminada x chapada diferenca %u; rgb chapada %.0f %.0f %.0f\n",
                coverage(disc), coverage(lit), max_diff(lit, flat), m.x, m.y, m.z);
    AUREA_CHECK(coverage(lit) > 0.005f);
    AUREA_CHECK(max_diff(disc, lit) > 8);
    AUREA_CHECK(max_diff(lit, flat) > 8);
    AUREA_CHECK(m.x > m.y * 2.0f && m.x > m.z * 2.0f);   // o vermelho do material
}

AUREA_TEST(Gpu, ParticularColorGradientChangesColorOverLife) {
    AUREA_REQUIRE_GPU();
    // (f) Gradiente de cor ao longo da vida: azul → vermelho. Todas nascem
    // juntas (estouro), então a idade é a mesma em todas.
    Scene3DRig rig(320, 180);
    const u64 id = particular_still(rig.e, 0.0f, 3.0f);
    particular_set(rig.e, id, ParticleParam::Burst, 3000.0f);
    particular_set(rig.e, id, ParticleParam::Lifetime, 2.0f);
    particular_set(rig.e, id, ParticleParam::EmitterType, static_cast<f32>(ParticleEmitter::Box));
    particular_set(rig.e, id, ParticleParam::EmitterWidth, 240.0f);
    particular_set(rig.e, id, ParticleParam::EmitterHeight, 120.0f);
    const f32 stops[8] = {0.0f, 0.0f, 0.0f, 1.0f, 1.0f, 1.0f, 0.0f, 0.0f};
    AUREA_CHECK(rig.e.set_particle_life_curves(id, 0, stops, 2));
    particular_seek(rig.e, 3);
    const Vec3 early = lit_mean(rig.capture(320));
    particular_seek(rig.e, 54);
    const Vec3 late = lit_mean(rig.capture(320));
    std::printf("    gradiente: q3 rgb %.0f %.0f %.0f -> q54 rgb %.0f %.0f %.0f\n", early.x, early.y, early.z, late.x, late.y, late.z);
    AUREA_CHECK(early.z > early.x * 3.0f);
    // u = 0,9: 90% vermelho LINEAR (sRGB ~243 x 89) — o fim do gradiente manda.
    AUREA_CHECK(late.x > late.z * 2.0f);
    // Sem paradas volta ao início → fim de sempre (laranja nos dois instantes).
    AUREA_CHECK(rig.e.set_particle_life_curves(id, 0, nullptr, 0));
    const Vec3 plain = lit_mean(rig.capture(320));
    AUREA_CHECK(plain.x > plain.z * 1.5f);
}

AUREA_TEST(Gpu, ParticularSphereAndBoxCollisionKeepParticlesOutside) {
    AUREA_REQUIRE_GPU();
    // (g) Colisão esfera/caixa: nenhuma partícula termina DENTRO do volume
    // (quem nasce dentro vai para a superfície; quem chega, quica).
    const f32 cx = 160.0f, cy = 90.0f;
    auto inside_sphere = [&](const Image8& img, f32 rad) {
        u32 in = 0, all = 0;
        for (u32 y = 0; y < img.height; ++y) for (u32 x = 0; x < img.width; ++x) {
            const u8* p = img.at(x, y);
            if (p[0] <= 8 && p[1] <= 8 && p[2] <= 8) continue;
            ++all;
            const f32 dx = static_cast<f32>(x) + 0.5f - cx, dy = static_cast<f32>(y) + 0.5f - cy;
            if (dx * dx + dy * dy < rad * rad) ++in;
        }
        return all ? static_cast<f32>(in) / static_cast<f32>(all) : 0.0f;
    };
    auto inside_box = [&](const Image8& img, f32 hx, f32 hy) {
        u32 in = 0, all = 0;
        for (u32 y = 0; y < img.height; ++y) for (u32 x = 0; x < img.width; ++x) {
            const u8* p = img.at(x, y);
            if (p[0] <= 8 && p[1] <= 8 && p[2] <= 8) continue;
            ++all;
            const f32 dx = static_cast<f32>(x) + 0.5f - cx, dy = static_cast<f32>(y) + 0.5f - cy;
            if (std::fabs(dx) < hx && std::fabs(dy) < hy) ++in;
        }
        return all ? static_cast<f32>(in) / static_cast<f32>(all) : 0.0f;
    };
    Scene3DRig rig(320, 180);
    const u64 id = particular_still(rig.e, 3000.0f, 3.0f);
    particular_set(rig.e, id, ParticleParam::EmitterType, static_cast<f32>(ParticleEmitter::Box));
    particular_set(rig.e, id, ParticleParam::EmitterWidth, 240.0f);
    particular_set(rig.e, id, ParticleParam::EmitterHeight, 140.0f);
    particular_set(rig.e, id, ParticleParam::Speed, 30.0f);
    particular_set(rig.e, id, ParticleParam::Spread, 360.0f);
    particular_seek(rig.e, 30);
    const Image8 free = rig.capture(320);
    const f32 s0 = inside_sphere(free, 37.0f), b0 = inside_box(free, 47.0f, 27.0f);
    particular_set(rig.e, id, ParticleParam::Collision, static_cast<f32>(ParticleCollision::Sphere));
    particular_set(rig.e, id, ParticleParam::CollisionRadius, 40.0f);
    particular_set(rig.e, id, ParticleParam::CollisionY, 0.0f);
    const Image8 sph = rig.capture(320);
    const f32 s1 = inside_sphere(sph, 37.0f);
    particular_set(rig.e, id, ParticleParam::Collision, static_cast<f32>(ParticleCollision::Box));
    particular_set(rig.e, id, ParticleParam::CollisionWidth, 100.0f);
    particular_set(rig.e, id, ParticleParam::CollisionHeight, 60.0f);
    particular_set(rig.e, id, ParticleParam::CollisionDepth, 200.0f);
    const Image8 box = rig.capture(320);
    const f32 b1 = inside_box(box, 47.0f, 27.0f);
    std::printf("    colisao: dentro da esfera %.4f -> %.4f; dentro da caixa %.4f -> %.4f (cobertura %.4f / %.4f)\n", s0, s1, b0, b1,
                coverage(sph), coverage(box));
    AUREA_CHECK(s0 > 0.05f && b0 > 0.05f);
    AUREA_CHECK(s1 < 0.002f);
    AUREA_CHECK(b1 < 0.002f);
    AUREA_CHECK(coverage(sph) > 0.01f && coverage(box) > 0.01f);
}

AUREA_TEST(Gpu, ParticularSeekRoundTripIsExactWithEverythingOn) {
    AUREA_REQUIRE_GPU();
    // (h) Tudo ligado (fonte de texto/forma, curvas, gradiente, aleatórios,
    // colisão esfera, rastro, aux com chance) — e, na 2ª volta, a partícula
    // de malha emitindo do modelo: seek ida e volta = o mesmo quadro.
    for (int variant = 0; variant < 2; ++variant) {
        Scene3DRig rig(320, 180);
        auto id = rig.e.add_particles(5);
        AUREA_CHECK(id.ok());
        if (!id.ok()) return;
        u64 src = 0;
        if (variant == 0) {
            auto t = rig.e.add_text("AUREA");
            src = t.ok() ? *t : 0;
            if (!src) { auto s = rig.e.add_shape(4); src = s.ok() ? *s : 0; }
            AUREA_CHECK(src != 0);
            if (!src) return;
            particular_set(rig.e, *id, ParticleParam::EmitterType,
                           static_cast<f32>(particular_layer(rig.e, src)->kind == LayerKind::Text ? ParticleEmitter::Text
                                                                                                  : ParticleEmitter::Layer));
            particular_set(rig.e, *id, ParticleParam::TrailLength, 0.05f);
            particular_set(rig.e, *id, ParticleParam::TrailWidth, 2.0f);
            particular_set(rig.e, *id, ParticleParam::TrailOpacity, 0.3f);
        } else {
            src = particular_triangle(rig.e);
            particular_set(rig.e, *id, ParticleParam::EmitterType, static_cast<f32>(ParticleEmitter::Mesh));
            particular_set(rig.e, *id, ParticleParam::ParticleType, static_cast<f32>(ParticleShape::Mesh));
            AUREA_CHECK(rig.e.set_particle_mesh(*id, src));
            particular_set(rig.e, *id, ParticleParam::StartSize, 18.0f);
        }
        AUREA_CHECK(rig.e.set_particle_source(*id, src));
        const f32 stops[12] = {0, 1, 1, 1, 0.5f, 1, 0.5f, 0, 1, 0.2f, 0.2f, 1};
        const f32 size[6] = {0, 0.2f, 0.3f, 1.5f, 1, 0};
        const f32 op[4] = {0, 1, 1, 0};
        AUREA_CHECK(rig.e.set_particle_life_curves(*id, 0, stops, 3));
        AUREA_CHECK(rig.e.set_particle_life_curves(*id, 1, size, 3));
        AUREA_CHECK(rig.e.set_particle_life_curves(*id, 2, op, 2));
        particular_set(rig.e, *id, ParticleParam::SizeRandom, 0.5f);
        particular_set(rig.e, *id, ParticleParam::OpacityRandom, 0.5f);
        particular_set(rig.e, *id, ParticleParam::ColorRandom, 0.5f);
        particular_set(rig.e, *id, ParticleParam::AuxProbability, 0.5f);
        particular_set(rig.e, *id, ParticleParam::Collision, static_cast<f32>(ParticleCollision::Sphere));
        particular_set(rig.e, *id, ParticleParam::CollisionRadius, 30.0f);
        particular_seek(rig.e, 40);
        const Image8 a = rig.capture(320);
        particular_seek(rig.e, 200);
        (void)rig.capture(320);
        particular_seek(rig.e, 7);
        (void)rig.capture(320);
        particular_seek(rig.e, 40);
        const Image8 b = rig.capture(320);
        std::printf("    %s: cobertura %.4f; ida e volta diferenca %u\n", variant == 0 ? "fonte+curvas+colisao" : "malha do modelo",
                    coverage(a), max_diff(a, b));
        AUREA_CHECK(coverage(a) > 0.002f);
        AUREA_CHECK_EQ(max_diff(a, b), 0u);
    }
}

AUREA_TEST(Gpu, ParticularSourcesTextureMeshAndCurvesSurviveSaveReopen) {
    AUREA_REQUIRE_GPU();
    // (i) Fonte, textura, malha e curvas voltam do arquivo (ids das camadas e
    // o asset da imagem), e o quadro reaberto é o mesmo.
    Scene3DRig rig(320, 180);
    u64 textId = 0;
    if (auto t = rig.e.add_text("AUREA"); t.ok()) textId = *t;
    else if (auto s = rig.e.add_shape(4); s.ok()) textId = *s;
    const u64 model = particular_triangle(rig.e);
    std::vector<u8> px(16 * 16 * 4, 255);
    auto img = rig.e.import_image(px.data(), 16, 16, "branca");
    AUREA_CHECK(img.ok() && model != 0 && textId != 0);
    if (!textId || !img.ok() || !model) return;
    const u64* text = &textId;
    particular_layer(rig.e, *text)->visible = false;
    particular_layer(rig.e, model)->visible = false;
    particular_layer(rig.e, *img)->visible = false;
    particular_seek(rig.e, 0);
    auto id = rig.e.add_particles(2);
    AUREA_CHECK(id.ok());
    if (!id.ok()) return;
    particular_set(rig.e, *id, ParticleParam::EmitterType, static_cast<f32>(ParticleEmitter::Layer));
    AUREA_CHECK(rig.e.set_particle_source(*id, *text));
    AUREA_CHECK(rig.e.set_particle_texture(*id, *img));
    AUREA_CHECK(rig.e.set_particle_mesh(*id, model));
    particular_set(rig.e, *id, ParticleParam::ParticleType, static_cast<f32>(ParticleShape::Mesh));
    particular_set(rig.e, *id, ParticleParam::StartSize, 16.0f);
    const f32 stops[8] = {0, 0.2f, 0.4f, 1, 1, 1, 0.8f, 0.1f};
    const f32 size[4] = {0, 0.3f, 1, 1.2f};
    AUREA_CHECK(rig.e.set_particle_life_curves(*id, 0, stops, 2));
    AUREA_CHECK(rig.e.set_particle_life_curves(*id, 1, size, 2));
    u64 links[4]{};
    AUREA_CHECK(rig.e.query_particle_links(*id, links));
    AUREA_CHECK(links[0] == *text && links[1] == *img && links[2] == model && links[3] != 0);
    particular_seek(rig.e, 45);
    const Image8 before = rig.capture(320);
    const std::string path = std::string(std::getenv("TEMP") ? std::getenv("TEMP") : ".") + "/aurea_teste_particular_b2.aurea";
    AUREA_CHECK(rig.e.save_project(path.c_str()).ok());
    AUREA_CHECK(rig.e.load_project(path.c_str()).ok());
    u64 again[4]{};
    AUREA_CHECK(rig.e.query_particle_links(*id, again));
    f32 c0[32]{}, c1[32]{};
    const u32 n0 = rig.e.query_particle_curve(*id, 0, c0, 32), n1 = rig.e.query_particle_curve(*id, 1, c1, 32);
    particular_seek(rig.e, 45);
    Image8 after = rig.capture(320);
    // O modelo reabre pelo caminho do arquivo; se ainda estiver carregando,
    // um quadro depois ele está.
    if (max_diff(before, after) != 0) after = rig.capture(320);
    std::printf("    salvo e reaberto: ligacoes %s, curvas %u/%u pontos, diferenca %u (cobertura %.4f)\n",
                (again[0] == links[0] && again[1] == links[1] && again[2] == links[2] && again[3] == links[3]) ? "iguais" : "DIFERENTES",
                n0, n1, max_diff(before, after), coverage(before));
    AUREA_CHECK(again[0] == links[0] && again[2] == links[2] && again[3] == links[3]);
    AUREA_CHECK_EQ(n0, 2u);
    AUREA_CHECK_EQ(n1, 2u);
    AUREA_CHECK_NEAR(c0[2], 0.4, 1e-6);
    AUREA_CHECK_NEAR(c1[3], 1.2, 1e-6);
    AUREA_CHECK(coverage(before) > 0.002f);
    AUREA_CHECK_EQ(max_diff(before, after), 0u);
    std::remove(path.c_str());
}

AUREA_TEST(Gpu, ParticularLogoBurstUsesTheTextLayer) {
    AUREA_REQUIRE_GPU();
    // Preset "Explosão de logo": com texto na composição, emite dos glifos.
    Scene3DRig rig(320, 180);
    auto text = rig.e.add_text("LOGO");
    if (!text.ok()) { std::printf("    sem fonte no host: pulado\n"); return; }
    auto id = rig.e.add_particles(9);
    AUREA_CHECK(id.ok());
    if (!id.ok()) return;
    u64 links[4]{};
    f32 q[static_cast<usize>(ParticleParam::Count)]{};
    AUREA_CHECK(rig.e.query_particle_links(*id, links));
    AUREA_CHECK(rig.e.query_particles(*id, q));
    AUREA_CHECK_EQ(links[0], *text);
    AUREA_CHECK_NEAR(q[static_cast<usize>(ParticleParam::EmitterType)], static_cast<f64>(ParticleEmitter::Text), 1e-6);
    // Sem texto: o ponto de antes.
    Scene3DRig bare(320, 180);
    auto id2 = bare.e.add_particles(9);
    AUREA_CHECK(id2.ok() && bare.e.query_particles(*id2, q));
    AUREA_CHECK_NEAR(q[static_cast<usize>(ParticleParam::EmitterType)], static_cast<f64>(ParticleEmitter::Point), 1e-6);
}

// =============================================================================
// Benchmark do Particular (opt-in: AUREA_BENCH=1). Host, não celular.
// =============================================================================
AUREA_TEST(Gpu, ParticularBenchmark) {
    AUREA_REQUIRE_GPU();
    const char* on = std::getenv("AUREA_BENCH");
    if (!on || on[0] != '1') { std::printf("(AUREA_BENCH=1 para rodar) "); return; }
    // Três montagens com a MESMA contagem viva:
    //   base   — caixa 1800x1000, disco 4 px, sem dados extras (o shader não lê o buffer);
    //   extras — a mesma caixa + gradiente, curva de opacidade, curva de tamanho
    //            PLANA (1) e variação de cor: mesmo preenchimento, custo do buffer;
    //   texto  — as mesmas curvas emitindo dos pixels de um texto (oculto).
    // GPU = timestamps do quadro inteiro (passe das partículas + composição +
    // saída), mediana de 7 depois de 1 de aquecimento.
    const u32 counts[6] = {10000, 50000, 100000, 250000, 500000, 1000000};
    auto measure = [](Engine& e, u32& slots, f64& mb) {
        std::vector<f32> samples;
        for (int i = 0; i < 8; ++i) {
            std::vector<u8> rgba;
            u32 w = 0, h = 0;
            AUREA_CHECK(e.capture_frame_rgba(1920, rgba, w, h).ok());
            const Engine::OffscreenMeasure m = e.last_offscreen_measure();
            if (i > 0 && m.gpuMeasured) samples.push_back(m.gpuMs);
            slots = m.particles;
            mb = static_cast<f64>(m.gpuUsedBytes) / (1024.0 * 1024.0);
        }
        std::sort(samples.begin(), samples.end());
        return samples.empty() ? -1.0f : samples[samples.size() / 2];
    };
    {
        Scene3DRig rig(1920, 1080);
        rig.e.set_offscreen_timers(true);
        u32 slots = 0;
        f64 mb = 0;
        const f32 ms = measure(rig.e, slots, mb);
        std::printf("\n    quadro 1920x1080 sem particulas: GPU %.3f ms, alocador da GPU %.1f MB\n", ms, mb);
    }
    std::printf("    %-8s %-9s %-9s %-9s %-9s %-10s %-11s %-11s\n", "N", "slots", "base ms", "extras ms", "texto ms", "GPU MB",
                "extras GPU KB", "extras CPU KB");
    for (u32 n : counts) {
        f32 ms[3]{};
        u32 slots = 0;
        f64 mb = 0;
        u64 gpuKb = 0, cpuKb = 0;
        for (int cfg = 0; cfg < 3; ++cfg) {
            Scene3DRig rig(1920, 1080);
            rig.e.set_offscreen_timers(true);
            u64 text = 0;
            if (cfg == 2) {
                if (auto t = rig.e.add_text("AUREA"); t.ok()) text = *t;
                else if (auto sh = rig.e.add_shape(4); sh.ok()) text = *sh;
                if (text) particular_layer(rig.e, text)->visible = false;
            }
            particular_seek(rig.e, 0);
            auto id = rig.e.add_particles(2);
            if (!id.ok()) { AUREA_CHECK(false); return; }
            // N vivas: vida 2 s, taxa N/2 por segundo; medido em 2,5 s.
            particular_set(rig.e, *id, ParticleParam::MaxParticles, static_cast<f32>(n));
            particular_set(rig.e, *id, ParticleParam::Lifetime, 2.0f);
            particular_set(rig.e, *id, ParticleParam::LifeRandom, 0.0f);
            particular_set(rig.e, *id, ParticleParam::Rate, static_cast<f32>(n) / 2.0f);
            particular_set(rig.e, *id, ParticleParam::StartSize, 4.0f);
            particular_set(rig.e, *id, ParticleParam::EndSize, 4.0f);
            particular_set(rig.e, *id, ParticleParam::AuxCount, 0.0f);
            particular_set(rig.e, *id, ParticleParam::EmitterType, static_cast<f32>(ParticleEmitter::Box));
            particular_set(rig.e, *id, ParticleParam::EmitterWidth, 1800.0f);
            particular_set(rig.e, *id, ParticleParam::EmitterHeight, 1000.0f);
            if (cfg > 0) {
                const f32 stops[8] = {0, 0.3f, 0.6f, 1, 1, 1, 0.5f, 0.1f};
                const f32 size[4] = {0, 1, 1, 1};
                const f32 op[6] = {0, 0.2f, 0.3f, 1, 1, 0.1f};
                (void)rig.e.set_particle_life_curves(*id, 0, stops, 2);
                (void)rig.e.set_particle_life_curves(*id, 1, size, 2);
                (void)rig.e.set_particle_life_curves(*id, 2, op, 3);
                particular_set(rig.e, *id, ParticleParam::ColorRandom, 0.3f);
            }
            if (cfg == 2) {
                particular_set(rig.e, *id, ParticleParam::EmitterType, static_cast<f32>(ParticleEmitter::Layer));
                if (text) (void)rig.e.set_particle_source(*id, text);
            }
            particular_seek(rig.e, 75);
            u32 sl = 0;
            ms[cfg] = measure(rig.e, sl, mb);
            if (cfg == 0) slots = sl;
            if (cfg == 2) {
                gpuKb = rig.e.renderer().heavy_stats().particleExtraGpuBytes / 1024;
                cpuKb = rig.e.renderer().heavy_stats().particleExtraCpuBytes / 1024;
            }
        }
        std::printf("    %-8u %-9u %-9.3f %-9.3f %-9.3f %-10.1f %-11llu %-11llu\n", n, slots, ms[0], ms[1], ms[2], mb,
                    static_cast<unsigned long long>(gpuKb), static_cast<unsigned long long>(cpuKb));
    }
}

// =============================================================================
// =============================================================================
// O Meio-tom tem de bater com o COLOR HALFTONE do After Effects (Fase 9.3): a
// grade é quadrada em pixels da imagem, girada pelo ângulo do canal, com passo
// de 2 × Max Radius, e o raio do ponto vai de Max Radius (canal com luz 0) a
// zero (canal com luz 1).
//
// Três imagens CHAPADAS fazem a prova, uma por canal de saída. Na quarta tinta
// (o preto, que o AE tem e o Aurea mapeia em max(R,G,B)) as três dão 255, então
// ela não põe tinta nenhuma em cima da medida. Em cada imagem um canal fica com
// luz 0 (tinta CHEIA: o ponto chega ao Max Radius e encosta no vizinho), outro
// com luz ~0,50 (MEIO raio) e o terceiro com luz 1 (SEM tinta):
//     R=  0 G=128 B=255 -> canal 1 cheio · canal 2 meio  · canal 3 vazio
//     R=128 G=255 B=  0 -> canal 1 meio  · canal 2 vazio · canal 3 cheio
//     R=255 G=  0 B=128 -> canal 1 vazio · canal 2 cheio · canal 3 meio
//
// O RAIO é medido pela MASSA de tinta (a média de 1 − saída, que é a própria
// cobertura já anti-serrilhada): raio = passo × raiz(massa/pi). Isso vale também
// para o ponto cheio, que encosta no vizinho e viraria uma mancha só.
// =============================================================================
AUREA_TEST(Gpu, HalftoneMatchesAfterEffectsColorHalftone) {
    AUREA_REQUIRE_GPU();
    constexpr u32 kW = 320, kH = 320;
    // 16 px de borda fora da medida: ali o centro de célula pode cair fora da
    // camada (o quadro acabou) e o ponto sai preto — não é o que se mede aqui.
    constexpr u32 kBorda = 16;

    struct Prova { u8 r, g, b; int cheio, meio; const char* nome; };
    const Prova provas[3] = {
        {0, 128, 255, 0, 1, "R=0 G=128 B=255"},
        {128, 255, 0, 2, 0, "R=128 G=255 B=0"},
        {255, 0, 128, 1, 2, "R=255 G=0 B=128"},
    };
    // Os padrões do AE: raio máximo 5 px (a meia-célula) e os ângulos 1..3.
    // Numa grade quadrada o ângulo só vale o quarto de volta (108 graus = 18).
    const f32 kAeMaxRadius = 5.0f;
    const f32 kAeAngulo[3] = {108.0f, 162.0f, 90.0f};

    // A tinta de um canal é 1 − o que ele mostra: a saída é 1 − cobertura, e a
    // leitura volta do LINEAR para o sRGB, que é onde a tinta foi definida.
    auto tinta = [&](const FloatImage& img, u32 x, u32 y, int ch) {
        return 1.0f - srgb_encode(img.at(x, y)[ch]);
    };
    // As manchas de tinta de um canal, contadas com 4-vizinhos (o limiar é a
    // metade da tinta). Serve para o PASSO e o ÂNGULO da grade — para o ponto
    // cheio, que encosta no vizinho, quem mede o raio é a massa.
    struct Dot { f32 x, y; };
    auto manchas = [&](const FloatImage& img, int ch) {
        std::vector<Dot> out;
        std::vector<u8> seen(static_cast<usize>(kW) * kH, 0);
        std::vector<u32> pilha;
        for (u32 y = 0; y < kH; ++y) {
            for (u32 x = 0; x < kW; ++x) {
                const u32 i = y * kW + x;
                if (seen[i] || tinta(img, x, y, ch) < 0.5f) continue;
                f64 sx = 0, sy = 0;
                u32 n = 0;
                pilha.clear();
                pilha.push_back(i);
                seen[i] = 1;
                while (!pilha.empty()) {
                    const u32 p = pilha.back();
                    pilha.pop_back();
                    const u32 cx = p % kW, cy = p / kW;
                    sx += cx;
                    sy += cy;
                    ++n;
                    const u32 nb[4] = {cx ? p - 1 : p, cx + 1 < kW ? p + 1 : p, cy ? p - kW : p,
                                       cy + 1 < kH ? p + kW : p};
                    for (u32 k = 0; k < 4; ++k) {
                        if (nb[k] == p || seen[nb[k]]) continue;
                        if (tinta(img, nb[k] % kW, nb[k] / kW, ch) < 0.5f) continue;
                        seen[nb[k]] = 1;
                        pilha.push_back(nb[k]);
                    }
                }
                const f32 cx = static_cast<f32>(sx / n), cy = static_cast<f32>(sy / n);
                // Mancha cortada na borda mente no centro: só as inteiras contam.
                if (cx < 14.0f || cy < 14.0f || cx > kW - 14.0f || cy > kH - 14.0f) continue;
                out.push_back(Dot{cx, cy});
            }
        }
        return out;
    };
    auto mediana = [](std::vector<f32> v) {
        if (v.empty()) return 0.0f;
        std::sort(v.begin(), v.end());
        return v[v.size() / 2];
    };
    // Passo e ângulo da grade: a média das QUATRO distâncias menores (no ideal
    // são todas o passo, e a média cancela a quantização do centro da mancha) e
    // o quarto de volta do ângulo do vizinho mais próximo.
    auto grade = [&](const std::vector<Dot>& d, f32& passo, f32& angulo) {
        std::vector<f32> ps;
        f64 c4 = 0, s4 = 0;
        for (usize i = 0; i < d.size(); ++i) {
            std::vector<f32> ds;
            for (usize j = 0; j < d.size(); ++j) {
                if (i == j) continue;
                const f32 dx = d[j].x - d[i].x, dy = d[j].y - d[i].y;
                ds.push_back(std::sqrt(dx * dx + dy * dy));
            }
            if (ds.size() < 4) continue;
            std::sort(ds.begin(), ds.end());
            ps.push_back((ds[0] + ds[1] + ds[2] + ds[3]) * 0.25f);
        }
        passo = mediana(ps);
        angulo = 0.0f;
        if (!ps.empty()) {
            for (usize i = 0; i < d.size(); ++i) {
                f32 melhor = 1e30f;
                usize quem = d.size();
                for (usize j = 0; j < d.size(); ++j) {
                    if (i == j) continue;
                    const f32 dx = d[j].x - d[i].x, dy = d[j].y - d[i].y;
                    const f32 dist = std::sqrt(dx * dx + dy * dy);
                    if (dist < melhor) { melhor = dist; quem = j; }
                }
                if (quem == d.size()) continue;
                const f64 t = std::atan2(static_cast<f64>(d[quem].y - d[i].y), static_cast<f64>(d[quem].x - d[i].x));
                c4 += std::cos(4.0 * t);
                s4 += std::sin(4.0 * t);
            }
            f64 g = std::atan2(s4, c4) / 4.0 * 180.0 / static_cast<f64>(aurea::kPi);
            if (g < 0.0) g += 90.0;   // o quarto de volta da grade quadrada
            angulo = static_cast<f32>(g);
        }
    };

    std::printf("\n    meio-tom (padroes do AE: passo 2 x 5 = 10,00 px; raio 5,00 no canal de luz 0"
                " e 2,49 no de luz 0,50)\n");
    for (const Prova& p : provas) {
        Scene s(kW, kH);
        const LayerId id = s.image(uniform_image(kW, kH, p.r, p.g, p.b), kW * 0.5f, kH * 0.5f);
        s.add_effect(id, effect_keys::kHalftone);   // tudo no padrão de fábrica
        const FloatImage img = s.render(FrameIndex{12});

        const int vazio = 3 - p.cheio - p.meio;
        f64 massaCheio = 0, massaMeio = 0, massaVazio = 0;
        f32 vazioMin = 1.0f;
        for (u32 y = kBorda; y < kH - kBorda; ++y) {
            for (u32 x = kBorda; x < kW - kBorda; ++x) {
                massaCheio += tinta(img, x, y, p.cheio);
                massaMeio += tinta(img, x, y, p.meio);
                massaVazio += tinta(img, x, y, vazio);
                vazioMin = std::min(vazioMin, srgb_encode(img.at(x, y)[vazio]));
            }
        }
        const f64 n = static_cast<f64>(kW - 2 * kBorda) * (kH - 2 * kBorda);
        const f32 tCheio = static_cast<f32>(massaCheio / n);
        const f32 tMeio = static_cast<f32>(massaMeio / n);
        const f32 tVazio = static_cast<f32>(massaVazio / n);

        f32 passo = 0, angulo = 0;
        const auto d = manchas(img, p.meio);
        grade(d, passo, angulo);
        const f32 rMeio = passo * std::sqrt(std::max(tMeio, 0.0f) / static_cast<f32>(aurea::kPi));
        const f32 rCheio = passo * std::sqrt(std::max(tCheio, 0.0f) / static_cast<f32>(aurea::kPi));
        const f32 esperado = std::fmod(kAeAngulo[p.meio], 90.0f);

        std::printf("      %-16s meio (canal %d): passo %5.2f px  raio %4.2f px  angulo %5.1f graus (AE %.0f)"
                    "  | cheio (canal %d): raio %4.2f px  | vazio (canal %d): tinta %.4f luz minima %.3f\n",
                    p.nome, p.meio + 1, static_cast<double>(passo), static_cast<double>(rMeio),
                    static_cast<double>(angulo), static_cast<double>(esperado), p.cheio + 1,
                    static_cast<double>(rCheio), vazio + 1, static_cast<double>(tVazio),
                    static_cast<double>(vazioMin));

        AUREA_CHECK(!d.empty());
        AUREA_CHECK_NEAR(passo, 2.0 * kAeMaxRadius, 0.25);   // a célula é 2 × Max Radius
        // A tolerância cobre a BORDA SUAVE (o "Suavidade da borda" de 30%, que
        // é um controle a mais do Aurea): ela engrossa o ponto pequeno e é
        // cortada pelas quinas da célula no ponto cheio, uns 3% para cada lado.
        AUREA_CHECK_NEAR(rMeio, 0.5 * kAeMaxRadius, 0.15);   // luz 0,50 -> meio raio
        AUREA_CHECK_NEAR(rCheio, kAeMaxRadius, 0.15);        // luz 0 -> o Max Radius
        AUREA_CHECK_NEAR(angulo, esperado, 2.0);             // o ângulo é o do canal
        AUREA_CHECK(tVazio < 0.005f);
        AUREA_CHECK(vazioMin > 0.99f);
    }
}

// -----------------------------------------------------------------------------
// Texto 3D piscando no preview (relato do beta): parado o texto sai com a cor
// do material; em reprodução, com a qualidade pesada reduzida pelo AUTO, a face
// da frente escurecia em quadros soltos. Mede a MESMA cena em qualidade cheia e
// na reduzida que o preview usa sob carga: a aparência do objeto não pode mudar.
// -----------------------------------------------------------------------------
AUREA_TEST(Gpu, Text3DKeepsItsShadingWhenPreviewQualityDrops) {
    AUREA_REQUIRE_GPU();
    Scene3DRig rig(320, 180);
    scene3d::Text3DSpec spec;
    spec.content = "Texto";
    spec.color = Vec4{1.0f, 0.35f, 0.3f, 1.0f};
    AUREA_CHECK(rig.e.add_text3d(spec).ok());

    TextureDesc d;
    d.width = 320;
    d.height = 180;
    d.format = SurfaceFormat::RGBA16F;
    d.renderTarget = true;
    d.transferSrc = true;
    const TextureHandle target = *rig.e.gpu()->create_texture(d);
    std::vector<u16> half(320 * 180 * 4);
    // Média do vermelho e do verde nos pixels do texto (os que não são fundo).
    auto medir = [&](f32& r, f32& g, u32& n) {
        AUREA_CHECK(aurea::test::retry_capture([&] { return rig.e.render_offscreen(target, 320, 180, true); }).ok());
        AUREA_CHECK(rig.e.gpu()->read_texture(target, half.data(), 320 * 8).ok());
        f64 sr = 0, sg = 0;
        n = 0;
        for (usize i = 0; i < half.size(); i += 4) {
            const f32 R = half_to_float(half[i]), G = half_to_float(half[i + 1]), B = half_to_float(half[i + 2]);
            if (R + G + B < 0.03f) continue;
            sr += R; sg += G; ++n;
        }
        r = n ? static_cast<f32>(sr / n) : 0.0f;
        g = n ? static_cast<f32>(sg / n) : 0.0f;
    };
    f32 r0, g0, r1, g1;
    u32 n0, n1;
    medir(r0, g0, n0);
    const f32 cheio = rig.e.preview_heavy_scale();
    rig.e.set_thermal(static_cast<u32>(ThermalState::Level::Critical), true);
    medir(r1, g1, n1);
    const f32 reduzido = rig.e.preview_heavy_scale();
    std::printf("    escala %.2f: vermelho %.4f verde %.4f (%u px) | escala %.2f: vermelho %.4f verde %.4f (%u px)\n",
                static_cast<double>(cheio), static_cast<double>(r0), static_cast<double>(g0), n0,
                static_cast<double>(reduzido), static_cast<double>(r1), static_cast<double>(g1), n1);
    AUREA_CHECK(reduzido < cheio);
    AUREA_CHECK(n0 > 500);
    // O objeto é o mesmo: cobertura e cor média praticamente iguais.
    AUREA_CHECK(std::abs(static_cast<i64>(n0) - static_cast<i64>(n1)) < static_cast<i64>(n0 / 20));
    // 7%: o AUTO troca MSAA 4× por 2× no degrau baixo — a borda do texto tem
    // menos degraus parciais (a média dos pixels "de texto" sobe um pouco).
    AUREA_CHECK_NEAR(r1, r0, 0.07f * std::max(r0, 0.01f));
    AUREA_CHECK_NEAR(g1, g0, 0.05f * std::max(g0, 0.01f) + 0.002f);
    rig.e.gpu()->destroy_texture(target);
}

// O ambiente (IBL) do preview é gerado UMA vez. Antes, trocar os mapas zerava a
// chave do ambiente e o preview pedia o mesmo ambiente de novo a cada quadro:
// o IBL era refeito em laço (texto/modelo 3D piscando entre a luz do HDRI e a
// do estúdio durante a reprodução, e a CPU esquentando).
AUREA_TEST(Gpu, PreviewEnvironmentIsBuiltOnceNotInALoop) {
    AUREA_REQUIRE_GPU();
    Scene3DRig rig(320, 180);
    scene3d::SceneRenderer& sr = rig.e.renderer().scene_renderer();
    scene3d::SceneEnvironment estudio;   // sem HDRI: chave 0
    const u64 antes = sr.environment_uploads();
    // Como o preview faz: um pedido por quadro, por 2 s de "reprodução".
    for (int q = 0; q < 400; ++q) {
        sr.request_environment(estudio, true);
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    const u64 subidas = sr.environment_uploads() - antes;
    std::printf("    ambiente: chave %llx, %llu subida(s) em 400 quadros\n",
                static_cast<unsigned long long>(sr.environment_key()), static_cast<unsigned long long>(subidas));
    AUREA_CHECK_EQ(sr.environment_key(), 0ull);
    AUREA_CHECK(subidas <= 1u);
}

AUREA_TEST(Gpu, HalationAddsWarmEdgesWithoutTintingHighlightCenter) {
    AUREA_REQUIRE_GPU();
    Scene s(128, 128);
    ImagePixels pixels = uniform_image(128, 128, 0, 0, 0);
    for (u32 y = 40; y < 88; ++y) for (u32 x = 40; x < 88; ++x) {
        u8* p = &pixels.rgba[(static_cast<usize>(y) * 128 + x) * 4];
        p[0] = p[1] = p[2] = 255;
    }
    const LayerId id = s.image(pixels, 64, 64);
    s.add_effect(id, effect_keys::kHalation);
    const FloatImage preview = s.render();
    const Vec4 halo = preview.v(91, 64);
    AUREA_CHECK(halo.x > 0.01f);
    AUREA_CHECK(halo.x > halo.y * 5.0f);
    AUREA_CHECK(halo.y > halo.z * 2.0f);
    AUREA_CHECK(near4(preview.v(64, 64), Vec4{1, 1, 1, 1}, 0.003f));
    AUREA_CHECK(preview.v(120, 64).x < 0.001f);
    for (f32 value : preview.px) AUREA_CHECK(std::isfinite(value));
    const FloatImage finalFrame = s.render(FrameIndex{0}, 1, true);
    for (usize i = 0; i < preview.px.size(); ++i) AUREA_CHECK_NEAR(preview.px[i], finalFrame.px[i], 0.001f);
}

AUREA_TEST(Gpu, HalationKeepsDarkImagesAndZeroStrengthUnchanged) {
    AUREA_REQUIRE_GPU();
    Scene s(64, 64);
    const LayerId id = s.image(uniform_image(64, 64, 60, 40, 20), 32, 32);
    const FloatImage before = s.render();
    EffectInstance& effect = s.add_effect(id, effect_keys::kHalation);
    const FloatImage dark = s.render();
    for (usize i = 0; i < before.px.size(); ++i) AUREA_CHECK_NEAR(before.px[i], dark.px[i], 0.001f);
    effect.params[0].constant.v[0] = 0.0f;
    effect.params[2].constant.v[0] = 0.0f;
    const FloatImage disabled = s.render();
    for (usize i = 0; i < before.px.size(); ++i) AUREA_CHECK_NEAR(before.px[i], disabled.px[i], 0.001f);
}

AUREA_TEST(Gpu, HalationAnimationSurvivesSaveReopenAndReverseSeek) {
    AUREA_REQUIRE_GPU();
    Scene3DRig rig(128, 128);
    const auto shape = rig.e.add_shape(0);
    AUREA_CHECK(shape.ok());
    if (!shape.ok()) return;
    Layer* layer = current_comp(rig.e)->layer(LayerId::unpack(*shape));
    layer->shape.bounds = Rect{0, 0, 48, 48};
    layer->shape.fillColor = Vec4{1, 1, 1, 1};
    layer->transform.anchor = Vec3{24, 24, 0};
    layer->transform.position = Vec3{64, 64, 0};
    Command add;
    add.type = CommandType::EffectAdd;
    add.effect_add.layer = LayerId::unpack(*shape);
    add.effect_add.effectType = effect_type_id(effect_keys::kHalation);
    add.effect_add.index = kInvalidIndex;
    AUREA_CHECK(rig.e.apply_command(add).ok());
    const u32 effectId = layer->effects[0].id;
    for (i64 frame : {0LL, 30LL}) {
        Command key;
        key.type = CommandType::KeyframeInsert;
        key.keyframe.track.layer = LayerId::unpack(*shape);
        key.keyframe.track.property = TrackProperty::EffectParam;
        key.keyframe.track.effectIndex = effectId;
        key.keyframe.track.effectParamIndex = param_track_key(2, 0);
        key.keyframe.time = FrameIndex{frame};
        key.keyframe.value = frame == 0 ? 0.0f : 200.0f;
        AUREA_CHECK(rig.e.apply_command(key).ok());
    }
    auto capture = [&](i64 frame) {
        Command seek;
        seek.type = CommandType::PlaybackSeek;
        seek.seek.time = tick_at(FrameIndex{frame}, 30.0);
        AUREA_CHECK(rig.e.apply_command(seek).ok());
        return rig.capture(128);
    };
    const Image8 end = capture(30), start = capture(0), middle = capture(15);
    AUREA_CHECK(max_diff(end, start) > 8);
    AUREA_CHECK(max_diff(middle, start) > 4);
    AUREA_CHECK(max_diff(end, capture(30)) == 0);
    const std::string path = std::string(std::getenv("TEMP") ? std::getenv("TEMP") : ".") + "/aurea_halation_roundtrip.aurea";
    AUREA_CHECK(rig.e.save_project(path.c_str()).ok());
    AUREA_CHECK(rig.e.load_project(path.c_str()).ok());
    AUREA_CHECK(max_diff(middle, capture(15)) == 0);
    AUREA_CHECK(max_diff(end, capture(30)) == 0);
    std::remove(path.c_str());
}

AUREA_TEST(Gpu, TextAnimatorColorKeysReachPixelsAndReopen) {
    AUREA_REQUIRE_GPU();
    Scene3DRig rig(640, 360);
    const auto id = rig.e.add_text("AUREA");
    AUREA_CHECK(id.ok()); if (!id.ok()) return;
    AUREA_CHECK_EQ(rig.e.add_text_animator(*id, kTextPropFill), 0);
    auto seek = [&](i64 f) { Command c; c.type = CommandType::PlaybackSeek; c.seek.time = tick_at(FrameIndex{f}, 30); AUREA_CHECK(rig.e.apply_command(c).ok()); };
    const u32 params[] = {text::kFillR, text::kFillG, text::kFillB};
    for (u32 channel = 0; channel < 3; ++channel) {
        AUREA_CHECK(rig.e.set_text_anim_param(*id, 0, params[channel], channel == 0 ? 1.f : 0.f));
        AUREA_CHECK(rig.e.toggle_text_anim_key(*id, 0, params[channel]));
    }
    const Image8 red = rig.capture(640);
    seek(30);
    for (u32 channel = 0; channel < 3; ++channel) AUREA_CHECK(rig.e.set_text_anim_param(*id, 0, params[channel], channel == 2 ? 1.f : 0.f));
    const Image8 blue = rig.capture(640);
    auto energy = [](const Image8& image, u32 channel) { u64 sum = 0; for (usize i = channel; i < image.rgba.size(); i += 4) sum += image.rgba[i]; return sum; };
    AUREA_CHECK(energy(red, 0) > energy(red, 2) + 10000);
    AUREA_CHECK(energy(blue, 2) > energy(blue, 0) + 10000);
    seek(15); const Image8 middle = rig.capture(640);
    AUREA_CHECK(max_diff(red, middle) > 40); AUREA_CHECK(max_diff(blue, middle) > 40);
    const std::string path = std::string(std::getenv("TEMP") ? std::getenv("TEMP") : ".") + "/aurea_text_color_pixels.aurea";
    AUREA_CHECK(rig.e.save_project(path.c_str()).ok()); AUREA_CHECK(rig.e.load_project(path.c_str()).ok());
    seek(15); AUREA_CHECK(max_diff(middle, rig.capture(640)) <= 3);
    std::remove(path.c_str());
}

AUREA_TEST(Gpu, AddTextAnimationCreatesVisibleMotionAtPlayhead) {
    AUREA_REQUIRE_GPU();
    Scene3DRig rig(640, 360);
    auto id = rig.e.add_text("Animacao Aurea");
    AUREA_CHECK(id.ok());
    if (!id.ok()) return;
    auto seek = [&](i64 frame) {
        Command c; c.type = CommandType::PlaybackSeek;
        c.seek.time = tick_at(FrameIndex{frame}, 30.0);
        AUREA_CHECK(rig.e.apply_command(c).ok());
    };
    const f32 full = coverage(rig.capture(640));
    AUREA_CHECK(full > 0.001f);
    seek(60);
    AUREA_CHECK_EQ(rig.e.add_text_animator(*id, kTextPropOpacity), 0);
    const f32 beginning = coverage(rig.capture(640));
    seek(75);
    const Image8 middle = rig.capture(640);
    const f32 half = coverage(middle);
    seek(90);
    const f32 end = coverage(rig.capture(640));
    seek(59);
    const f32 previous = coverage(rig.capture(640));
    std::printf("    new text animation: coverage full %.5f, before %.5f, start %.5f, middle %.5f, end %.5f\n", full, previous, beginning, half, end);
    AUREA_CHECK(beginning < full * 0.05f);
    AUREA_CHECK(half > full * 0.2f && half < full * 0.8f);
    AUREA_CHECK(std::fabs(end - full) < full * 0.03f);
    AUREA_CHECK(std::fabs(previous - full) < full * 0.03f);
    const std::string path = std::string(std::getenv("TEMP") ? std::getenv("TEMP") : ".") + "/aurea_text_animation_creation.aurea";
    AUREA_CHECK(rig.e.save_project(path.c_str()).ok());
    AUREA_CHECK(rig.e.load_project(path.c_str()).ok());
    seek(75);
    AUREA_CHECK(max_diff(middle, rig.capture(640)) <= 3);
    seek(120);
    AUREA_CHECK(rig.e.apply_text_preset(*id, 8));
    const f32 presetStart = coverage(rig.capture(640));
    seek(135);
    const f32 presetMid = coverage(rig.capture(640));
    seek(150);
    const f32 presetEnd = coverage(rig.capture(640));
    AUREA_CHECK(presetStart < full * 0.05f);
    AUREA_CHECK(presetMid > full * 0.2f && presetMid < full * 0.8f);
    AUREA_CHECK(std::fabs(presetEnd - full) < full * 0.03f);
    seek(119);
    AUREA_CHECK(std::fabs(coverage(rig.capture(640)) - full) < full * 0.03f);
    std::remove(path.c_str());
}


AUREA_TEST(Gpu, CreatedCameraAndNullDepthTracksRenderAndReload) {
    AUREA_REQUIRE_GPU();
    Scene3DRig rig(320, 180);
    auto shapeId = rig.e.add_shape(0);
    AUREA_CHECK(shapeId.ok());
    if (!shapeId.ok()) return;
    auto layer = [&](u64 id) { return current_comp(rig.e)->layer(LayerId::unpack(id)); };
    auto* shape = layer(*shapeId);
    shape->threeD = true;
    shape->shape.bounds = Rect{0, 0, 100, 50};
    shape->shape.filled = true;
    shape->shape.strokeWidth = 0;
    shape->shape.fillColor = Vec4{0.2f, 0.6f, 1, 1};
    shape->transform.position = Vec3{160, 90, 0};
    shape->transform.anchor = Vec3{50, 25, 0};
    const Image8 implicitCamera = rig.capture(320);
    auto camera = rig.e.add_camera();
    AUREA_CHECK(camera.ok());
    if (!camera.ok()) return;
    AUREA_CHECK(layer(*camera)->camera.active);
    AUREA_CHECK(layer(*camera)->tracks.empty());
    AUREA_CHECK(max_diff(implicitCamera, rig.capture(320)) <= 2);
    auto secondCamera = rig.e.add_camera();
    AUREA_CHECK(secondCamera.ok());
    if (!secondCamera.ok()) return;
    // 0.3.0: a primeira continua ativa (vale a visível mais de cima, como no
    // AE); antes ela era desligada para sempre ao criar a segunda.
    AUREA_CHECK(layer(*camera)->camera.active);
    AUREA_CHECK(layer(*secondCamera)->camera.active);
    auto parent = rig.e.add_null(true);
    AUREA_CHECK(parent.ok());
    if (!parent.ok()) return;
    // Transform UI chooses XYZ key groups from this POD even at default Z=0.
    bridge::LayerDetailPOD nullDetail{};
    AUREA_CHECK(rig.e.query_layer_detail(*parent, nullDetail));
    AUREA_CHECK((nullDetail.flags & bridge::kLayerRowFlagThreeD) != 0);
    AUREA_CHECK(nullDetail.position[2] == 0);
    set_parent(rig.e, *shapeId, *parent);
    auto key = [&](u64 id, TrackProperty property, i64 time, f32 value) {
        Command c;
        c.type = CommandType::KeyframeInsert;
        c.keyframe.track.layer = LayerId::unpack(id);
        c.keyframe.track.property = property;
        c.keyframe.track.effectIndex = kInvalidIndex;
        c.keyframe.track.effectParamIndex = 0;
        c.keyframe.time = FrameIndex{time}; c.keyframe.value = value;
        AUREA_CHECK(rig.e.apply_command(c).ok());
    };
    key(*parent, TrackProperty::PositionZ, 0, 0);
    key(*parent, TrackProperty::PositionZ, 30, 180);
    key(*secondCamera, TrackProperty::PositionX, 0, 160);
    key(*secondCamera, TrackProperty::PositionX, 30, 190);
    seek_frame(rig.e, 0);
    const Image8 first = rig.capture(320);
    seek_frame(rig.e, 30);
    const Image8 moved = rig.capture(320);
    AUREA_CHECK(coverage(first) > 0.03f);
    AUREA_CHECK(coverage(moved) < coverage(first) * 0.6f);
    AUREA_CHECK(max_diff(first, moved) > 20);
    const std::string path = std::string(std::getenv("TEMP") ? std::getenv("TEMP") : ".") + "/aurea_created_camera_null_depth.aurea";
    AUREA_CHECK(rig.e.save_project(path.c_str()).ok());
    AUREA_CHECK(rig.e.load_project(path.c_str()).ok());
    seek_frame(rig.e, 30);
    AUREA_CHECK(max_diff(moved, rig.capture(320)) <= 2);
    seek_frame(rig.e, 0);
    AUREA_CHECK(max_diff(first, rig.capture(320)) <= 2);
    std::remove(path.c_str());
}

AUREA_TEST(Gpu, NewText3DIsStaticWithoutPresetAnimation) {
    AUREA_REQUIRE_GPU();
    Scene3DRig rig(320, 180);
    scene3d::Text3DSpec spec;
    spec.content = "Static";
    auto text = rig.e.add_text3d(spec);
    AUREA_CHECK(text.ok());
    if (!text.ok()) return;
    const auto* layer = current_comp(rig.e)->layer(LayerId::unpack(*text));
    AUREA_CHECK_EQ(layer->model.animationClip, -1);
    scene3d::Text3DSpec saved;
    AUREA_CHECK(rig.e.query_text3d(*text, saved));
    AUREA_CHECK_EQ(saved.animation, 0u);
    seek_frame(rig.e, 0);
    const Image8 first = rig.capture(320);
    AUREA_CHECK(coverage(first) > 0.005f);
    seek_frame(rig.e, 30);
    AUREA_CHECK(max_diff(first, rig.capture(320)) <= 2);
}

AUREA_TEST(Gpu, GlitchifyModulesFreezeAndFinalQualityAreDeterministic) {
    AUREA_REQUIRE_GPU();
    Scene scene(96, 64);
    ImagePixels pixels = uniform_image(96, 64, 0, 0, 0);
    for (u32 y = 0; y < 64; ++y) for (u32 x = 0; x < 96; ++x) {
        const usize at = (y * 96 + x) * 4;
        pixels.rgba[at] = static_cast<u8>((x * 73 + y * 19) % 256);
        pixels.rgba[at + 1] = static_cast<u8>((x * 11 + y * 47) % 256);
        pixels.rgba[at + 2] = static_cast<u8>((x * 31 + y * 7) % 256);
    }
    const auto id = scene.image(std::move(pixels), 48, 32);
    EffectInstance& effect = scene.add_effect(id, effect_keys::kGlitchify);
    auto neutral = [&] {
        for (u32 p : {1u, 2u, 3u, 9u, 10u, 11u, 13u, 14u, 15u, 16u}) effect.params[p].constant.v[0] = 0;
        effect.params[0].constant.v[0] = 8;
        effect.params[12].constant.v[0] = 16;
        effect.params[6].constant.v[0] = 0;
    };
    auto difference = [](const FloatImage& a, const FloatImage& b) {
        f32 maxError = 0;
        for (usize i = 0; i < a.px.size(); ++i) maxError = std::max(maxError, std::fabs(a.px[i] - b.px[i]));
        return maxError;
    };
    neutral();
    const FloatImage original = scene.render();
    const u32 params[] = {3, 10, 11, 13, 14, 15, 16};
    const f32 values[] = {6, 7, 20, 20, 24, 75, 100};
    for (u32 i = 0; i < 7; ++i) {
        neutral(); effect.params[params[i]].constant.v[0] = values[i];
        const FloatImage altered = scene.render(FrameIndex{12});
        AUREA_CHECK(difference(original, altered) > 0.02f);
        for (f32 value : altered.px) AUREA_CHECK(std::isfinite(value));
    }
    neutral();
    effect.params[13].constant.v[0] = 24;
    effect.params[14].constant.v[0] = 20;
    effect.params[15].constant.v[0] = 60;
    const FloatImage frame12 = scene.render(FrameIndex{12});
    AUREA_CHECK(difference(frame12, scene.render(FrameIndex{27})) > 0.02f);
    AUREA_CHECK(difference(frame12, scene.render(FrameIndex{12})) < 0.001f);
    AUREA_CHECK(difference(frame12, scene.render(FrameIndex{12}, 1, true)) < 0.001f);
    effect.params[6].constant.v[0] = 1;
    const FloatImage frozen = scene.render(FrameIndex{0});
    AUREA_CHECK(difference(frozen, scene.render(FrameIndex{99})) < 0.001f);
    effect.params[7].constant.v[0] = 0;
    AUREA_CHECK(difference(original, scene.render(FrameIndex{99})) < 0.001f);
}

AUREA_TEST(Gpu, GlitchifyNewControlsAnimateAndSurviveSaveLoad) {
    AUREA_REQUIRE_GPU();
    Scene3DRig rig(128, 128);
    const auto id = rig.e.add_shape(0);
    AUREA_CHECK(id.ok()); if (!id.ok()) return;
    Layer* layer = current_comp(rig.e)->layer(LayerId::unpack(*id));
    layer->shape.bounds = Rect{0, 0, 48, 48}; layer->shape.fillColor = Vec4{1, 1, 1, 1};
    layer->transform.anchor = Vec3{24, 24, 0}; layer->transform.position = Vec3{64, 64, 0};
    Command add; add.type = CommandType::EffectAdd; add.effect_add.layer = LayerId::unpack(*id);
    add.effect_add.effectType = effect_type_id(effect_keys::kGlitchify); add.effect_add.index = kInvalidIndex;
    AUREA_CHECK(rig.e.apply_command(add).ok());
    EffectInstance& effect = layer->effects.back();
    for (u32 p : {1u, 2u, 3u, 9u}) effect.params[p].constant.v[0] = 0;
    for (i64 frame : {0LL, 30LL}) {
        Command key; key.type = CommandType::KeyframeInsert;
        key.keyframe.track = TrackRef{LayerId::unpack(*id), TrackProperty::EffectParam, effect.id, param_track_key(11, 0)};
        key.keyframe.time = FrameIndex{frame}; key.keyframe.value = frame == 0 ? 0.0f : 25.0f;
        AUREA_CHECK(rig.e.apply_command(key).ok());
    }
    auto capture = [&](i64 frame) {
        Command seek; seek.type = CommandType::PlaybackSeek; seek.seek.time = tick_at(FrameIndex{frame}, 30.0);
        AUREA_CHECK(rig.e.apply_command(seek).ok()); return rig.capture(128);
    };
    const Image8 original = capture(0), end = capture(30), middle = capture(15);
    AUREA_CHECK(max_diff(original, end) > 20);
    AUREA_CHECK(max_diff(original, middle) > 10);
    AUREA_CHECK(max_diff(end, capture(30)) == 0);
    const std::string path = std::string(std::getenv("TEMP") ? std::getenv("TEMP") : ".") + "/aurea_glitchify_extended.aurea";
    AUREA_CHECK(rig.e.save_project(path.c_str()).ok());
    AUREA_CHECK(rig.e.load_project(path.c_str()).ok());
    AUREA_CHECK(max_diff(middle, capture(15)) == 0);
    AUREA_CHECK(max_diff(end, capture(30)) == 0);
    std::remove(path.c_str());
}

AUREA_TEST(Gpu, SceneObserverChangesPreviewButNeverExport) {
    AUREA_REQUIRE_GPU();
    Scene scene(160, 90, 30.0);
    const auto id = scene.solid(65, 40, Vec4{1, .1f, .05f, 1}, 80, 45);
    scene.comp->layer(id)->threeD = true;
    const FloatImage timeline = scene.render();
    SceneEditorView observer; observer.enabled = true; observer.yaw = 48; observer.pitch = 25; observer.distance = 2;
    const FloatImage workspace = scene.render(FrameIndex{0}, 1, false, observer);
    const FloatImage exported = scene.render(FrameIndex{0}, 1, true, observer);
    const FloatImage reference = scene.render(FrameIndex{0}, 1, true);
    double changed = 0, exportError = 0, coverage = 0;
    for (u32 y = 0; y < 90; ++y) for (u32 x = 0; x < 160; ++x) {
        const Vec4 a = timeline.v(x, y), b = workspace.v(x, y);
        const Vec4 c = exported.v(x, y), d = reference.v(x, y);
        changed += std::fabs(a.x - b.x); coverage += b.x;
        exportError += std::fabs(c.x - d.x) + std::fabs(c.y - d.y) + std::fabs(c.z - d.z);
    }
    AUREA_CHECK(changed > 100);
    AUREA_CHECK(coverage > 50);
    AUREA_CHECK(exportError < .001);
}

AUREA_TEST(Gpu, EditableLightsAndMaterialOverridesRenderAndReload) {
    AUREA_REQUIRE_GPU();
    Scene3DRig rig(320, 180);
    ModelImport mi; mi.path = write_triangle_gltf(true, 1, 1, 1);
    const auto result = rig.e.import_model(mi); AUREA_CHECK(result.ok()); if (!result.ok()) return;
    const u64 id = *result;
    auto* comp = current_comp(rig.e);
    auto* layer = comp->layer(LayerId::unpack(id));
    layer->model.unitScale = 100; layer->transform.position.x = 90;
    const auto secondId = comp->add_layer(LayerKind::Model3D, "shared asset second instance");
    auto* second = comp->layer(secondId);
    second->model = layer->model; second->transform = layer->transform;
    second->transform.position.x = 230; second->threeD = true; second->end = comp->duration();
    AUREA_CHECK_EQ(rig.e.query_materials(id, nullptr, 0), 1u);
    AUREA_CHECK(rig.e.set_material_param(id, 0, 0, 0).ok());
    AUREA_CHECK(rig.e.set_material_param(id, 0, 2, 0).ok());
    const auto green = rig.capture(320);
    AUREA_CHECK(rig.e.set_material_param(id, 0, 3, .25f).ok());
    const auto translucent = rig.capture(320);
    AUREA_CHECK(max_diff(green, translucent) > 30);
    AUREA_CHECK(rig.e.set_material_param(id, 0, 3, 1).ok());
    AUREA_CHECK(max_diff(green, rig.capture(320)) == 0);
    double leftR = 0, leftG = 0, rightR = 0, rightG = 0;
    for (u32 y = 0; y < green.height; ++y) for (u32 x = 0; x < green.width; ++x) {
        const usize offset = (static_cast<usize>(y) * green.width + x) * 4;
        if (x < 160) { leftR += green.rgba[offset]; leftG += green.rgba[offset + 1]; }
        else { rightR += green.rgba[offset]; rightG += green.rgba[offset + 1]; }
    }
    AUREA_CHECK(leftG > 10000); AUREA_CHECK(leftR < leftG * .01);
    AUREA_CHECK(rightR > 10000); AUREA_CHECK(std::fabs(rightR - rightG) < rightR * .01);
    for (i64 frame : {0, 30}) {
        Command c; c.type = CommandType::KeyframeInsert;
        c.keyframe.track = TrackRef{LayerId::unpack(id), TrackProperty::MaterialParam, 0, 0};
        c.keyframe.time = FrameIndex{frame}; c.keyframe.value = frame == 0 ? 0 : 1;
        AUREA_CHECK(rig.e.apply_command(c).ok());
    }
    seek_frame(rig.e, 30); const auto yellow = rig.capture(320);
    AUREA_CHECK(max_diff(green, yellow) > 100);
    const auto lightId = rig.e.add_light(1); AUREA_CHECK(lightId.ok());
    f32 values[10]{}; AUREA_CHECK(rig.e.query_light(*lightId, values)); AUREA_CHECK_EQ(values[0], 1.0f);
    Command light; light.type = CommandType::LayerSetLightParam; light.shape_param = ShapeParamPayload{LayerId::unpack(*lightId), 1, 12};
    AUREA_CHECK(rig.e.apply_command(light).ok());
    AUREA_CHECK(rig.e.query_light(*lightId, values)); AUREA_CHECK_EQ(values[1], 12.0f);
    // 1.2.0 (relatório #21): com luz na cena, o material "sem iluminação" do arquivo passa a
    // recebê-la — a luz muda o objeto. O projeto reaberto dá os mesmos quadros iluminados.
    seek_frame(rig.e, 30); const auto yellowLit = rig.capture(320);
    seek_frame(rig.e, 0); const auto greenLit = rig.capture(320);
    AUREA_CHECK(max_diff(yellow, yellowLit) > 0 || max_diff(green, greenLit) > 0);
    const std::string path = std::string(std::getenv("TEMP") ? std::getenv("TEMP") : ".") + "/aurea_material_override_render.aurea";
    AUREA_CHECK(rig.e.save_project(path.c_str()).ok()); AUREA_CHECK(rig.e.load_project(path.c_str()).ok());
    seek_frame(rig.e, 30); AUREA_CHECK(max_diff(yellowLit, rig.capture(320)) == 0);
    seek_frame(rig.e, 0); AUREA_CHECK(max_diff(greenLit, rig.capture(320)) == 0);
    AUREA_CHECK(rig.e.query_light(*lightId, values)); AUREA_CHECK_EQ(values[1], 12.0f);
    std::remove(path.c_str());
}

AUREA_TEST(Gpu, LightIntensityKeyframesChangeActualPbrPixels) {
    AUREA_REQUIRE_GPU();
    const std::string path = write_triangle_gltf(true, 1, 1, 1);
    std::ifstream input(path); std::string json((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>()); input.close();
    const std::string marker = ",\"extensions\":{\"KHR_materials_unlit\":{}}";
    const auto unlit = json.find(marker); AUREA_CHECK(unlit != std::string::npos); if (unlit == std::string::npos) return;
    json.erase(unlit, marker.size());
    const std::string litPath = path + ".lit.gltf"; { std::ofstream output(litPath); output << json; }
    Scene3DRig rig(320, 180); ModelImport mi; mi.path = litPath;
    const auto model = rig.e.import_model(mi); AUREA_CHECK(model.ok()); if (!model.ok()) return;
    current_comp(rig.e)->environment().intensity = 0; // Isolate direct light from the bright studio IBL.
    const auto light = rig.e.add_light(0); AUREA_CHECK(light.ok()); if (!light.ok()) return;
    for (i64 frame : {0, 30}) {
        Command c; c.type = CommandType::KeyframeInsert;
        c.keyframe.track = TrackRef{LayerId::unpack(*light), TrackProperty::LightIntensity, kInvalidIndex, 0};
        c.keyframe.time = FrameIndex{frame}; c.keyframe.value = frame == 0 ? 0 : 5;
        AUREA_CHECK(rig.e.apply_command(c).ok());
    }
    seek_frame(rig.e, 0); const auto dark = rig.capture(320);
    seek_frame(rig.e, 30); const auto bright = rig.capture(320);
    std::printf("    direct light pixel delta=%u darkCoverage=%f brightCoverage=%f\n", max_diff(dark, bright), coverage(dark), coverage(bright));
    AUREA_CHECK(max_diff(dark, bright) > 20);
    // Material trocado medido com luz que NÃO satura: a 5× o branco difuso e o
    // metal áspero (com compensação multi-espalhamento) já encostam no teto do
    // tone map e ficam iguais. Quadro 6 = intensidade 1.
    seek_frame(rig.e, 6); const auto soft = rig.capture(320);
    AUREA_CHECK(rig.e.set_material_param(*model, 0, 4, 1).ok());
    // Metal POLIDO: o metal branco áspero com compensação multi-espalhamento
    // reflete quase a mesma energia que o branco difuso (teste da fornalha
    // branca) — a diferença visível é a do lóbulo concentrado.
    AUREA_CHECK(rig.e.set_material_param(*model, 0, 5, .15f).ok());
    const auto softMetal = rig.capture(320);
    std::printf("    material change delta at intensity 1: %u\n", max_diff(soft, softMetal));
    AUREA_CHECK(max_diff(soft, softMetal) > 10);
    seek_frame(rig.e, 30);
    f32 values[10]{}; AUREA_CHECK(rig.e.query_light(*light, values)); AUREA_CHECK_EQ(values[1], 5.0f);
    seek_frame(rig.e, 0); AUREA_CHECK(rig.e.query_light(*light, values)); AUREA_CHECK_EQ(values[1], 0.0f);
    std::remove(litPath.c_str());
}

#if defined(AUREA_TEST_VULKAN)
AUREA_TEST(Gpu, BounceElasticStepsDrivePreviewAndFinalRendering) {
    AUREA_REQUIRE_GPU();
    Scene scene(160, 64);
    scene.comp->set_duration(FrameIndex{1001});
    const auto id = scene.solid(8, 8, {1,1,1,1}, 20, 32);
    auto& track = scene.comp->layer(id)->tracks.get_or_create(TrackProperty::PositionX);
    track.set(FrameIndex{0}, 20); track.set(FrameIndex{1000}, 100);
    for (auto mode : {Interpolation::Bounce, Interpolation::Elastic, Interpolation::Steps}) {
        track.set_interpolation(FrameIndex{0}, mode, .33f, 0, .67f, 1);
        const auto preview = scene.render(FrameIndex{160});
        const auto finalFrame = scene.render(FrameIndex{160}, 1, true);
        f32 delta = 0;
        for (usize i=0; i<preview.px.size(); ++i) delta=std::max(delta,std::fabs(preview.px[i]-finalFrame.px[i]));
        AUREA_CHECK(delta < 0.001f);
        double weightedX=0,total=0;
        for (u32 y=0; y<64; ++y) for (u32 x=0; x<160; ++x) {
            const float value = preview.px[(y*160+x)*4];
            weightedX += (x+.5)*value; total += value;
        }
        AUREA_CHECK(total > 50);
        const float expected = mode == Interpolation::Bounce ? 28.192f
            : mode == Interpolation::Elastic ? 130.6642f : 20.f;
        AUREA_CHECK_NEAR(weightedX/total, expected, .7);
    }
}
#endif

AUREA_TEST(Gpu, RawPlaybackBypassesTransformsEffectsAndOtherLayers) {
    AUREA_REQUIRE_GPU();
    Scene scene(800,800);
    SyntheticConfig config; config.width=128; config.height=72;
    auto id=scene.video(config,9000,9000,0.01f);
    scene.solid(800,800,{1,0,0,1},400,400);
    scene.add_effect(id,effect_keys::kGaussianBlur).params[0].constant.v[0] = 40.0f;
    auto* layer=scene.comp->layer(id);
    auto* asset=scene.project.asset(layer->source);
    auto& g=gpu();
    FrameSnapshot snapshot;
    for (u64 frame=1;frame<1500;++frame) {
        g.renderer.prepare_raw(id,*layer,*asset,0,scene.media,frame,DecodeMode::Still,0,1,1,snapshot);
        if (!snapshot.missingVideoFrames) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    AUREA_CHECK_EQ(snapshot.compWidth,128u); AUREA_CHECK_EQ(snapshot.compHeight,72u);
    AUREA_CHECK_EQ(snapshot.layers.size(),1u);
    AUREA_CHECK(snapshot.plans.empty() && snapshot.scenes.empty() && snapshot.maskData.empty() && snapshot.glyphs.empty());
    AUREA_CHECK_EQ(snapshot.missingVideoFrames,0u);
    RenderSettings settings; settings.rawPlayback=true;
    OffscreenTarget target{g.target(128,72),128,72};
    FrameStats stats; RenderTimings timings;
    AUREA_CHECK(g.renderer.render(snapshot,settings,&target,stats,timings).ok());
    AUREA_CHECK_EQ(stats.passesExecuted,1u); // decode/color conversion only; no compositor/effect graph
    g.backend.wait_idle();
    std::vector<u16> pixels(128*72*4);
    AUREA_CHECK(g.backend.read_texture(target.texture,pixels.data(),128*8).ok());
    double energy=0; for (usize i=0;i<pixels.size();i+=4) energy+=half_to_float(pixels[i])+half_to_float(pixels[i+1])+half_to_float(pixels[i+2]);
    AUREA_CHECK(energy>100);
    AUREA_CHECK_EQ(scene.comp->width(),800u); AUREA_CHECK_EQ(scene.comp->height(),800u);
    AUREA_CHECK_NEAR(layer->transform.position.x,9000,0.001);
}

#if defined(AUREA_TEST_VULKAN)
AUREA_TEST(GpuPattern, ProceduralPatternsPreserveAlphaAreStaticAndChangeWithPhase) {
    AUREA_REQUIRE_GPU();
    for (const char* key : {effect_keys::kStripes, effect_keys::kRadialRays, effect_keys::kGrid}) {
        Scene s(128, 128);
        const LayerId layer = s.image(uniform_image(96, 96, 255, 255, 255, 128), 64, 64);
        auto& effect = s.add_effect(layer, key);
        effect.params[0].constant = ParamValue::scalar(8.f);
        effect.params[2].constant = ParamValue::scalar(0.f);
        effect.params[6].constant = ParamValue::color(1.f, 0.f, 0.f, 1.f);
        const FloatImage a = s.render();
        const FloatImage again = s.render(FrameIndex{80});
        AUREA_CHECK(a.px == again.px);
        AUREA_CHECK_NEAR(a.v(4, 4).x, 0.f, .001f);
        AUREA_CHECK_NEAR(a.v(4, 4).y, 0.f, .001f);
        // Red stays at the input coverage everywhere, even where green is removed.
        AUREA_CHECK_NEAR(a.v(61, 60).x, 128.f / 255.f, .008f);
        effect.params[3].constant = ParamValue::scalar(.37f);
        const FloatImage shifted = s.render();
        double difference = 0;
        for (usize i = 0; i < a.px.size(); ++i) difference += std::abs(a.px[i] - shifted.px[i]);
        AUREA_CHECK_MSG(difference > 10, key);
        effect.params[1].constant = ParamValue::scalar(0.f);
        const FloatImage off = s.render();
        AUREA_CHECK_NEAR(off.v(61, 60).y, 128.f / 255.f, .008f);
        effect.params[1].constant = ParamValue::scalar(100.f);
        const FloatImage filled = s.render();
        AUREA_CHECK_NEAR(filled.v(61, 60).y, 0.f, .008f);
    }
}
#endif

#if defined(AUREA_TEST_VULKAN)
AUREA_TEST(GpuText3DLayout, LetterRotationCylinderAndPbrFinishReachTheRenderer) {
    AUREA_REQUIRE_GPU();
    Scene3DRig rig(640, 640);
    scene3d::Text3DSpec spec; spec.content = "LOOP\nTHIS\nLOOP";
    spec.depth = .22f; spec.bevel = true; spec.bevelWidth = .014f; spec.bevelDepth = .02f;
    spec.color = {.65f, .86f, .94f, 1}; spec.metallic = .7f; spec.roughness = .32f;
    auto id = rig.e.add_text3d(spec); AUREA_CHECK(id.ok()); if (!id.ok()) return;
    Command add; add.type = CommandType::EffectAdd; add.effect_add.layer = LayerId::unpack(*id);
    add.effect_add.effectType = effect_type_id(effect_keys::kText3DLayout); add.effect_add.index = kInvalidIndex;
    AUREA_CHECK(rig.e.apply_command(add).ok());
    auto* comp = rig.e.project()->timeline().composition(rig.e.project()->timeline().current());
    auto* layer = comp->layer(LayerId::unpack(*id));
    layer->transform.rotation = {-8, 0, 0};
    layer->model.unitScale = 160.f;
    const u32 effectId = layer->effects.back().id;
    auto value = [&](u32 index, f32 v) {
        Command c; c.type = CommandType::EffectSetParam; c.effect_param.layer = LayerId::unpack(*id);
        c.effect_param.effect = EffectId{effectId, 0}; c.effect_param.paramIndex = index; c.effect_param.value = v;
        AUREA_CHECK(rig.e.apply_command(c).ok());
    };
    const Image8 flat = rig.capture(640);
    value(1, 45.f); const Image8 rotated = rig.capture(640);
    AUREA_CHECK(max_diff(flat, rotated) > 50);
    seek_frame(rig.e, 30); const Image8 still = rig.capture(640);
    AUREA_CHECK(max_diff(rotated, still) <= 1);
    value(1, 0.f); value(0, 45.f); const Image8 rotatedX = rig.capture(640);
    AUREA_CHECK(max_diff(flat, rotatedX) > 50);
    value(0, 0.f); value(3, 260.f); const Image8 cylinder = rig.capture(640);
    AUREA_CHECK(max_diff(flat, cylinder) > 50);
    AUREA_CHECK(rig.e.query_text3d(*id, spec)); spec.surfaceFinish = 1;
    AUREA_CHECK(rig.e.set_text3d(*id, spec).ok()); const Image8 brushed = rig.capture(640);
    AUREA_CHECK(max_diff(cylinder, brushed) > 5);
    if (const char* dir = std::getenv("AUREA_EVIDENCE_DIR")) {
        AUREA_CHECK(write_png(std::string(dir) + "/text3d-flat.png", flat));
        AUREA_CHECK(write_png(std::string(dir) + "/text3d-letter-rotation.png", rotated));
        AUREA_CHECK(write_png(std::string(dir) + "/text3d-letter-rotation-x.png", rotatedX));
        AUREA_CHECK(write_png(std::string(dir) + "/text3d-cylinder.png", cylinder));
        AUREA_CHECK(write_png(std::string(dir) + "/text3d-brushed.png", brushed));
    }
}

AUREA_TEST(GpuText3DMaterial, CinematicMetalRendersWithLetterRotationsAndStableFrames) {
    AUREA_REQUIRE_GPU();
    Scene3DRig rig(1200, 440);
    scene3d::Text3DSpec spec; spec.content = "3D TEXT"; spec.separateGlyphs = true;
    if (const char* font = std::getenv("AUREA_REFERENCE_FONT")) spec.fontPath = font;
    AUREA_CHECK(scene3d::apply_text3d_material_preset(spec, 6));
    auto id = rig.e.add_text3d(spec); AUREA_CHECK(id.ok()); if (!id.ok()) return;
    auto* comp = current_comp(rig.e);
    auto* layer = comp->layer(LayerId::unpack(*id));
    auto asset = rig.e.model_asset(layer->model.scene.pack()); AUREA_CHECK(asset != nullptr); if (!asset) return;
    layer->model.unitScale = 900.f / asset->bounds.extent().x;
    layer->transform.rotation = {-9.f, -7.f, -1.5f};
    EffectRegistry registry; register_builtin_effects(registry);
    for (u32 i = 0; i < asset->nodes.size(); ++i) {
        EffectInstance effect; effect.type = effect_type_id(effect_keys::kText3DLayout); effect.id = layer->alloc_effect_id();
        initialize_instance(effect, *registry.params(effect.type));
        static constexpr f32 rotations[] = {-5, 6, -8, 4, 7, -3};
        effect.params[2].constant = ParamValue::scalar(rotations[i % 6]);
        effect.params[6].constant = effect.params[7].constant = ParamValue::scalar(static_cast<f32>(i + 1));
        layer->effects.push_back(effect);
    }
    const Image8 textured = rig.capture(1200);
    AUREA_CHECK(coverage(textured) > .07f);
    seek_frame(rig.e, 15); const Image8 same = rig.capture(1200);
    AUREA_CHECK(max_diff(textured, same) <= 1);
    spec.surfaceFinish = 0;
    AUREA_CHECK(rig.e.set_text3d(*id, spec).ok());
    const Image8 smooth = rig.capture(1200);
    AUREA_CHECK(max_diff(textured, smooth) > 15);
    spec.surfaceFinish = 4; AUREA_CHECK(rig.e.set_text3d(*id, spec).ok());
    comp = current_comp(rig.e); comp->environment().intensity = .25f;
    auto light = [&](Vec3 position, Vec3 color, f32 intensity) {
        const auto lightId = rig.e.add_light(1); AUREA_CHECK(lightId.ok()); if (!lightId.ok()) return;
        auto* node = current_comp(rig.e)->layer(LayerId::unpack(*lightId));
        node->transform.position = position; node->light.color = Vec4{color, 1}; node->light.intensity = intensity;
    };
    // Candela na escala física (altura 440 px = 2 m → 220 px/m): a mesma luz
    // de antes, quando a intensidade ia crua em px² (320000 e 90000).
    light({940, 40, -360}, {1.f, .93f, .85f}, 320000.f / (220.f * 220.f));
    light({180, 400, -100}, {1.f, .22f, .025f}, 90000.f / (220.f * 220.f));
    const Image8 cinematic = rig.capture(1200);
    AUREA_CHECK(max_diff(textured, cinematic) > 30);
    if (const char* dir = std::getenv("AUREA_EVIDENCE_DIR")) {
        AUREA_CHECK(write_png(std::string(dir) + "/cinematic-metal.png", textured));
        AUREA_CHECK(write_png(std::string(dir) + "/cinematic-metal-smooth.png", smooth));
        AUREA_CHECK(write_png(std::string(dir) + "/cinematic-metal-lighting.png", cinematic));
    }
}
#endif

#if defined(AUREA_TEST_VULKAN)
AUREA_TEST(CameraShakeGpu, SameTimestampAt24_30_60FpsAndMixPreservesAlpha) {
    AUREA_REQUIRE_GPU();
    std::vector<FloatImage> frames;
    for (const int fps : {24,30,60}) {
        Scene s(96,64,fps); s.comp->set_transparent_background(true);
        auto px = uniform_image(96,64,0,0,0,128);
        for (u32 y=0;y<64;++y) for (u32 x=0;x<96;++x) {
            const usize i=(y*96+x)*4; px.rgba[i]=((x/7+y/9)%2) ? 200:20; px.rgba[i+1]=u8(x*2);
        }
        const auto id=s.image(px,48,32); auto& effect=s.add_effect(id,effect_keys::kShake);
        effect.params[5].constant=ParamValue::scalar(8);
        effect.params[9].constant=ParamValue::scalar(10);
        const auto full=s.render(FrameIndex{fps}); frames.push_back(full);
        effect.params[7].constant=ParamValue::scalar(0); const auto original=s.render(FrameIndex{fps});
        effect.params[7].constant=ParamValue::scalar(50); const auto half=s.render(FrameIndex{fps});
        for (usize i=0;i<full.px.size();++i) AUREA_CHECK_NEAR(half.px[i],(full.px[i]+original.px[i])*.5f,.004f);
        effect.params[7].constant=ParamValue::scalar(100); effect.params[11].constant=ParamValue::scalar(100);
        const auto blurred=s.render(FrameIndex{fps});
        for (usize i=3;i<blurred.px.size();i+=4) AUREA_CHECK_NEAR(blurred.px[i],128.f/255.f,.004f);
    }
    for (usize n=1;n<frames.size();++n) for (usize i=0;i<frames[0].px.size();++i)
        AUREA_CHECK_NEAR(frames[0].px[i],frames[n].px[i],.001f);
}

AUREA_TEST(LightSweepGpu, BeamHasPixelWidthKeepsAlphaAndFollowsCenterKeys) {
    AUREA_REQUIRE_GPU();
    Scene s(160,80); s.comp->set_transparent_background(true);
    const auto id=s.image(uniform_image(160,80,32,32,32,128),80,40);
    auto& e=s.add_effect(id,effect_keys::kLightSweep);
    e.params[1].constant=ParamValue::scalar(40); e.params[4].constant=ParamValue::scalar(0);
    e.params[5].constant=ParamValue::scalar(0); e.params[11].constant=ParamValue::scalar(0);
    const auto center=s.render();
    AUREA_CHECK(center.v(80,40).x > center.v(60,40).x+.1f);
    AUREA_CHECK_NEAR(center.v(55,40).x,center.v(10,40).x,.005f);
    for (usize i=3;i<center.px.size();i+=4) AUREA_CHECK_NEAR(center.px[i],128.f/255.f,.003f);
    s.comp->layer(id)->tracks.get_or_create(TrackProperty::EffectParam,e.id,param_track_key(9,0)).set(FrameIndex{30},.25f);
    const auto moved=s.render(FrameIndex{30});
    AUREA_CHECK(moved.v(40,40).x > moved.v(80,40).x+.1f);
    e.params[12].constant=ParamValue::scalar(2); const auto cutout=s.render(FrameIndex{30});
    AUREA_CHECK(cutout.v(40,40).w > .1f); AUREA_CHECK_NEAR(cutout.v(100,40).w,0,.001f);
}

AUREA_TEST(Gpu, TimeWarpRgbBeyondEndUsesLastFrameWithoutDecoderTimeout) {
    AUREA_REQUIRE_GPU();
    Scene s(128,72,30.0);SyntheticConfig cfg;
    cfg.width=64;cfg.height=36;cfg.frameCount=300;cfg.pattern=SyntheticPattern::FrameGray;
    const auto id=s.video(cfg,64,36,.5f);
    const auto last=s.render(FrameIndex{299});
    (void)s.render(FrameIndex{0});
    auto& effect=s.add_effect(id,effect_keys::kTimeWarpRgb);
    for(u32 i=0;i<3;++i)effect.params[i].constant=ParamValue::scalar(120);
    effect.params[3].constant=ParamValue::scalar(1); // seconds: beyond source duration
    effect.params[4].constant=ParamValue::scalar(100);
    effect.params[5].constant=ParamValue::boolean(true);
    const auto begin=std::chrono::steady_clock::now();
    const auto beyond=s.render(FrameIndex{0});
    const auto elapsed=std::chrono::duration<f64,std::milli>(std::chrono::steady_clock::now()-begin).count();
    f32 error=0;for(usize i=0;i<last.px.size();++i)error=std::max(error,std::abs(last.px[i]-beyond.px[i]));
    std::printf("    endpoint error %.5f, %.1f ms ",error,elapsed);
    AUREA_CHECK(error<.02f);AUREA_CHECK(elapsed<2000);
}
AUREA_TEST(CornerPinGpu, MovesContentAndKeyframesWithoutMovingLayer) {
    AUREA_REQUIRE_GPU();
    Scene s(180,100);s.comp->set_transparent_background(true);
    const auto id=s.image(quadrants(128,72),64,36);
    auto& e=s.add_effect(id,effect_keys::kCornerPin);
    for(u32 i=0;i<4;++i)e.params[i*2].constant.v[0]+=25;
    const auto moved=s.render();
    AUREA_CHECK(moved.v(5,18).w<.001f);
    AUREA_CHECK(near4(moved.v(45,18),{1,0,0,1},.01f));
    AUREA_CHECK(near4(moved.v(130,18),{0,1,0,1},.01f));
    AUREA_CHECK(near4(moved.v(45,54),{0,0,1,1},.01f));
    AUREA_CHECK(near4(moved.v(130,54),{1,1,1,1},.01f));
    auto* l=s.comp->layer(id);AUREA_CHECK_NEAR(l->transform.position.x,64,.001);
    for(u32 i=0;i<4;++i)l->tracks.get_or_create(TrackProperty::EffectParam,e.id,param_track_key(i*2,0)).set(FrameIndex{30},e.params[i*2].constant.v[0]+12.5f);
    const auto animated=s.render(FrameIndex{30});AUREA_CHECK(animated.v(40,18).w<.001f);AUREA_CHECK(near4(animated.v(60,18),{1,0,0,1},.01f));
    (void)write_png("build/prompt04/corner-pin-gpu.png",animated.encoded());
}
#endif

#if defined(AUREA_TEST_VULKAN)
AUREA_TEST(EnvironmentTexture, PanoramaFollowsCameraRotationNotTranslationAndSurvivesReopen) {
    AUREA_REQUIRE_GPU();
    Scene3DRig rig(320,180);
    auto pano=uniform_image(256,128,0,0,0,255);
    for(u32 y=0;y<128;++y) for(u32 x=0;x<256;++x) {
        const usize i=(y*256+x)*4;
        pano.rgba[i]=(x<85?220:20); pano.rgba[i+1]=(x>=85&&x<171?210:15); pano.rgba[i+2]=(x>=171?220:20);
        if ((x / 8) % 2) for (u32 channel = 0; channel < 3; ++channel) pano.rgba[i + channel] /= 4;
    }
    const std::string png="build/prompt03/environment-panorama.png";
    AUREA_CHECK(write_png(png,Image8{256,128,pano.rgba}));
    const auto environment = rig.e.import_hdri(png.c_str(), 0, true);
    AUREA_CHECK(environment.ok());
    AUREA_CHECK(rig.e.environment_background());
    Command undoImport; undoImport.type = CommandType::Undo;
    AUREA_CHECK(rig.e.apply_command(undoImport).ok());
    AUREA_CHECK(!rig.e.environment_background());
    AUREA_CHECK(!current_comp(rig.e)->environment().hdri.valid());
    Command redoImport; redoImport.type = CommandType::Redo;
    AUREA_CHECK(rig.e.apply_command(redoImport).ok());
    AUREA_CHECK(rig.e.environment_background());
    const auto base=rig.capture(320);
    AUREA_CHECK(coverage(base)>.99f);
    const u64 cid=add_test_camera(rig.e,Vec3{160,90,-216},kDefaultFov180);
    auto* cam=current_comp(rig.e)->layer(LayerId::unpack(cid));
    const auto camera=rig.capture(320);
    cam->transform.position.x+=2000; cam->transform.position.z-=1000;
    AUREA_CHECK(max_diff(camera,rig.capture(320))<=1); // infinite panorama has no translation parallax
    cam->transform.rotation.y=90;
    const auto rotated=rig.capture(320);
    AUREA_CHECK(max_diff(camera,rotated)>80);
    cam->transform.rotation.y=0;
    auto* comp = current_comp(rig.e);
    const auto trackingId = comp->add_layer(LayerKind::Shape, "Tracked source");
    auto* tracking = comp->layer(trackingId);
    tracking->visible = false;
    tracking->transform.position = {160, 90, 0};
    tracking->transform.anchor = {160, 90, 0};
    cam = comp->layer(LayerId::unpack(cid));
    cam->cameraTrackSource = trackingId;
    cam->camera.trackingSourceSize = {320, 180};
    const auto unframed = rig.capture(320);
    tracking->transform.position.x += 96;
    const auto reframed = rig.capture(320);
    AUREA_CHECK(max_diff(unframed, reframed) > 60);
    for (u32 x : {24u, 80u, 160u, 200u}) for (u32 channel = 0; channel < 4; ++channel)
        AUREA_CHECK_NEAR(unframed.at(x,90)[channel], reframed.at(x + 96,90)[channel], 2);
    cam->cameraTrackSource = {};
    AUREA_CHECK(rig.e.set_environment_params(1,90));
    const auto spun=rig.capture(320);
    AUREA_CHECK(max_diff(camera,spun)>80);
    const std::string save="build/prompt03/environment-roundtrip.aurea";
    AUREA_CHECK(rig.e.save_project(save.c_str()).ok());
    AUREA_CHECK(rig.e.load_project(save.c_str()).ok());
    AUREA_CHECK(rig.e.environment_background());
    AUREA_CHECK(max_diff(spun,rig.capture(320))<=1);
    AUREA_CHECK(rig.e.set_environment_background(false));
    AUREA_CHECK(coverage(rig.capture(320))<.001f);
    Command undo; undo.type=CommandType::Undo;
    AUREA_CHECK(rig.e.apply_command(undo).ok());
    AUREA_CHECK(rig.e.environment_background());
    AUREA_CHECK(max_diff(spun,rig.capture(320))<=1);
    AUREA_CHECK(write_png("build/prompt03/environment-render.png",spun));
    const auto overlay=rig.e.add_shape(0); AUREA_CHECK(overlay.ok());
    auto* foreground=current_comp(rig.e)->layer(LayerId::unpack(*overlay));
    foreground->shape.bounds={0,0,48,48};foreground->shape.fillColor={0,0,1,1};
    foreground->transform.anchor={24,24,0};foreground->transform.position={160,90,0};
    const auto composed=rig.capture(320);
    AUREA_CHECK(composed.at(160,90)[2]>240);
    AUREA_CHECK(composed.at(160,90)[0]<10); // panorama never covers foreground layers
    const auto cube = rig.e.add_shape3d(0, "HDRI isolation");
    AUREA_CHECK(cube.ok());
    if (cube.ok()) {
        const auto object = rig.e.import_hdri(png.c_str(), *cube);
        AUREA_CHECK(object.ok());
        const auto* scene = current_comp(rig.e);
        AUREA_CHECK(environment.ok() && scene->environment().hdri.pack() == *environment);
        AUREA_CHECK(rig.e.environment_background());
        const auto* layer = scene->layer(LayerId::unpack(*cube));
        AUREA_CHECK(layer && object.ok() && layer->environmentAsset == *object);
    }
}

AUREA_TEST(GlitchifyGpu, ModulesAreDeterministicInSecondsAndTransitionClearsAlpha) {
    AUREA_REQUIRE_GPU();
    std::vector<FloatImage> rendered;
    for(int fps:{24,30,60}) {
        Scene s(128,96,fps); s.comp->set_transparent_background(true);
        auto px=uniform_image(128,96,0,0,0,255);
        for(u32 y=0;y<96;++y)for(u32 x=0;x<128;++x) {
            const usize i=(y*128+x)*4;px.rgba[i]=u8(x*2);px.rgba[i+1]=u8(y*2);px.rgba[i+2]=u8((x+y)%2*255);
        }
        const auto id=s.image(px,64,48); auto& fx=s.add_effect(id,effect_keys::kGlitchify);
        fx.params[20].constant=ParamValue::scalar(15);fx.params[21].constant=ParamValue::scalar(20);
        fx.params[23].constant=ParamValue::scalar(12);fx.params[24].constant=ParamValue::scalar(30);
        fx.params[31].constant=ParamValue::scalar(40);fx.params[34].constant=ParamValue::scalar(50);
        const auto frame=s.render(FrameIndex{fps});rendered.push_back(frame);
        (void)s.render(FrameIndex{fps*2});const auto reverse=s.render(FrameIndex{fps});
        for(usize i=0;i<frame.px.size();++i) AUREA_CHECK_NEAR(frame.px[i],reverse.px[i],.001f);
        fx.params[29].constant=ParamValue::scalar(100);
        const auto invisible=s.render(FrameIndex{fps});
        for(usize i=3;i<invisible.px.size();i+=4) AUREA_CHECK_NEAR(invisible.px[i],0,.001f);
    }
    for(usize n=1;n<rendered.size();++n)for(usize i=0;i<rendered[0].px.size();++i)
        AUREA_CHECK_NEAR(rendered[0].px[i],rendered[n].px[i],.001f);
}

AUREA_TEST(MediaLabGpu, JpegCompressionQualityDamageAndAlpha) {
    AUREA_REQUIRE_GPU();
    Scene s(67,49);s.comp->set_transparent_background(true);
    auto pixels=reference_image(67,49);
    for(u32 y=0;y<49;++y)for(u32 x=0;x<67;++x)if(x<4||y<3)pixels.rgba[(y*67+x)*4+3]=0;
    const auto id=s.image(pixels,33.5f,24.5f);const auto original=s.render();
    auto& fx=s.add_effect(id,effect_keys::kJpegGlitch);
    fx.params[0].constant=ParamValue::scalar(100);fx.params[1].constant=ParamValue::scalar(0);fx.params[11].constant=ParamValue::scalar(0);
    const auto high=s.render();
    fx.params[0].constant=ParamValue::scalar(5);const auto low=s.render();
    double highError=0,lowError=0,alphaError=0;
    for(usize i=0;i<original.px.size();++i){AUREA_CHECK(std::isfinite(low.px[i]));if(i%4==3)alphaError+=std::abs(high.px[i]-original.px[i]);else{highError+=std::abs(high.px[i]-original.px[i]);lowError+=std::abs(low.px[i]-original.px[i]);}}
    std::printf(" JPEG error high=%.5f low=%.5f ",highError/original.px.size(),lowError/original.px.size());
    AUREA_CHECK(highError/original.px.size()<.015);AUREA_CHECK(lowError>highError*2);AUREA_CHECK(alphaError<.01);
    fx.params[1].constant=ParamValue::scalar(80);fx.params[2].constant=ParamValue::scalar(80);
    const auto first=s.render(FrameIndex{30});(void)s.render(FrameIndex{60});const auto repeated=s.render(FrameIndex{30});
    double damage=0;for(usize i=0;i<first.px.size();++i){AUREA_CHECK_NEAR(first.px[i],repeated.px[i],.001f);damage+=std::abs(first.px[i]-low.px[i]);}
    AUREA_CHECK(damage>10);AUREA_CHECK(write_png("build/effects-packages/jpeg-glitch.png",first.encoded()));
}

AUREA_TEST(MediaLabGpu, AnalogSignalRecoversColorAndFreezesReproducibly) {
    AUREA_REQUIRE_GPU();Scene s(96,64);s.comp->set_transparent_background(true);
    const auto id=s.image(uniform_image(96,64,180,90,40),48,32);const auto original=s.render();
    auto& fx=s.add_effect(id,effect_keys::kAnalogSignal);
    for(u32 index:{0u,2u,7u,8u,9u,10u,11u,14u})fx.params[index].constant=ParamValue::scalar(0);
    const auto decoded=s.render();AUREA_CHECK(near4(decoded.v(48,32),original.v(48,32),.04f));
    fx.params[0].constant=ParamValue::scalar(80);fx.params[2].constant=ParamValue::scalar(30);fx.params[15].constant=ParamValue::boolean(true);
    const auto first=s.render(FrameIndex{7}),second=s.render(FrameIndex{89});
    double difference=0;for(usize i=0;i<first.px.size();++i){AUREA_CHECK(std::isfinite(first.px[i]));AUREA_CHECK_NEAR(first.px[i],second.px[i],.001f);difference+=std::abs(first.px[i]-decoded.px[i]);}
    AUREA_CHECK(difference>10);AUREA_CHECK(write_png("build/effects-packages/signal.png",first.encoded()));
}

AUREA_TEST(MediaLabGpu, Glow2SpreadsLightAndToneMapsWithoutClippingAlpha) {
    AUREA_REQUIRE_GPU();Scene s(128,96);s.comp->set_transparent_background(true);
    const auto id=s.solid(12,12,{1,1,1,1},64,48);auto& fx=s.add_effect(id,effect_keys::kDeepGlow2);
    fx.params[0].constant=ParamValue::scalar(35);fx.params[2].constant=ParamValue::scalar(0);fx.params[1].constant=ParamValue::scalar(3);
    const auto glow=s.render();AUREA_CHECK(glow.v(64,48).x>1);AUREA_CHECK(glow.v(77,48).w>0);AUREA_CHECK(glow.v(1,1).w<.001f);
    fx.params[11].constant=ParamValue::scalar(2);const auto mapped=s.render();
    for(usize i=0;i<mapped.px.size();i+=4){AUREA_CHECK(std::isfinite(mapped.px[i]));AUREA_CHECK(mapped.px[i]>=0&&mapped.px[i]<=mapped.px[i+3]+.002f);}
    fx.params[13].constant=ParamValue::scalar(1);const auto only=s.render();AUREA_CHECK(only.v(64,48).w<=1);
    AUREA_CHECK(write_png("build/effects-packages/deep-glow-2.png",mapped.encoded()));
}

AUREA_TEST(MediaLabGpu, ShadowStudioHasDropLongAndInnerOcclusion) {
    AUREA_REQUIRE_GPU();Scene s(128,96);s.comp->set_transparent_background(true);
    const auto id=s.solid(24,24,{1,1,1,1},40,40);auto& fx=s.add_effect(id,effect_keys::kShadowStudio3);
    fx.params[0].constant=ParamValue::scalar(0);fx.params[1].constant=ParamValue::scalar(30);fx.params[2].constant=ParamValue::scalar(0);fx.params[3].constant=ParamValue::scalar(0);
    auto drop=s.render();AUREA_CHECK(drop.v(70,40).w>.6f);AUREA_CHECK(drop.v(70,40).x<.001f);AUREA_CHECK(drop.v(40,40).x>.99f);AUREA_CHECK(drop.v(10,40).w<.001f);
    fx.params[0].constant=ParamValue::scalar(1);fx.params[6].constant=ParamValue::color(0,0,0,1);
    auto extended=s.render();AUREA_CHECK(extended.v(56,40).w>.6f);
    fx.params[8].constant=ParamValue::boolean(true);auto inner=s.render();AUREA_CHECK(inner.v(56,40).w<.001f);AUREA_CHECK(inner.v(29,40).x<.5f);AUREA_CHECK(inner.v(29,40).w>.99f);
    fx.params[8].constant=ParamValue::boolean(false);fx.params[3].constant=ParamValue::scalar(8);fx.params[2].constant=ParamValue::scalar(35);
    AUREA_CHECK(write_png("build/effects-packages/shadow-studio-3.png",s.render().encoded()));
}

AUREA_TEST(MediaLabGpu, TraceryDetectsSeparateColorRegionsAndFollowsMovement) {
    AUREA_REQUIRE_GPU();Scene s(128,96);s.comp->set_transparent_background(true);
    auto source=uniform_image(128,96,0,0,0);
    for(u32 y=20;y<36;++y)for(u32 x=12;x<28;++x){auto i=(y*128+x)*4;source.rgba[i]=255;}
    for(u32 y=52;y<72;++y)for(u32 x=86;x<110;++x){auto i=(y*128+x)*4;source.rgba[i]=255;}
    // A green distractor must not be tracked by the red key.
    for(u32 y=10;y<25;++y)for(u32 x=65;x<80;++x)source.rgba[(y*128+x)*4+1]=255;
    const auto id=s.image(source,64,48);auto& fx=s.add_effect(id,effect_keys::kTracery);
    fx.params[0].constant=ParamValue::color(1,0,0,1);fx.params[5].constant=ParamValue::color(0,1,1,1);fx.params[7].constant=ParamValue::scalar(0);fx.params[9].constant=ParamValue::scalar(100);
    fx.params[12].constant=ParamValue::scalar(0);fx.params[13].constant=ParamValue::boolean(true);fx.params[15].constant=ParamValue::scalar(2);fx.params[17].constant=ParamValue::scalar(0);
    const auto boxes=s.render();
    AUREA_CHECK(boxes.v(12,25).w>.4f);AUREA_CHECK(boxes.v(86,60).w>.4f);AUREA_CHECK(boxes.v(65,15).w<.001f);AUREA_CHECK(boxes.v(52,44).w<.001f);
    fx.params[7].constant=ParamValue::scalar(4);const auto linked=s.render();AUREA_CHECK(linked.v(59,45).w>.1f);
    AUREA_CHECK(write_png("build/effects-packages/tracery.png",linked.encoded()));
    s.comp->layer(id)->transform.position.x+=10;const auto moved=s.render();AUREA_CHECK(moved.v(22,25).w>.4f);AUREA_CHECK(moved.v(12,25).w<.001f);
}

AUREA_TEST(MediaLabGpu, Benchmark720pAndNonSequentialFrames) {
    if(!std::getenv("AUREA_MEDIA_LAB_BENCH")){std::printf(" (skipped: AUREA_MEDIA_LAB_BENCH) ");return;}
    AUREA_REQUIRE_GPU();
    const char* keys[]={effect_keys::kJpegGlitch,effect_keys::kAnalogSignal,effect_keys::kDeepGlow2,effect_keys::kShadowStudio3,effect_keys::kTracery};
    std::ofstream report("build/effects-packages/performance.csv");report<<"effect,width,height,mean_ms,max_ms\n";
    for(const char* key:keys){
        Scene s(1280,720);s.comp->set_transparent_background(true);const auto id=s.image(reference_image(1280,720),640,360);(void)s.add_effect(id,key);
        (void)s.render();double sum=0,maximum=0;const i64 frames[]={0,15,3,45,9,15};
        for(i64 frame:frames){const auto start=std::chrono::steady_clock::now();const auto image=s.render(FrameIndex{frame});const double elapsed=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count();sum+=elapsed;maximum=std::max(maximum,elapsed);
            bool finite=true;for(auto value:image.px)finite=finite&&std::isfinite(value);AUREA_CHECK(finite);
        }
        std::printf("\n    %s: mean %.2f ms, max %.2f ms (host + readback) ",key,sum/6,maximum);report<<key<<",1280,720,"<<sum/6<<","<<maximum<<"\n";
    }
}

AUREA_TEST(ScrubScene, ImagePlanesRemainVisibleAcrossReverseSeeksWithCamera) {
    AUREA_REQUIRE_GPU();
    Scene3DRig rig(320,180);
    auto px=uniform_image(120,80,235,35,170,255);
    auto id=rig.e.import_image(px.rgba.data(),120,80,"scrub-image"); AUREA_CHECK(id.ok());
    auto* l=current_comp(rig.e)->layer(LayerId::unpack(*id));l->threeD=true;
    l->tracks.get_or_create(TrackProperty::RotationY).set(FrameIndex{0},-25);
    l->tracks.get_or_create(TrackProperty::RotationY).set(FrameIndex{100},25);
    (void)add_test_camera(rig.e,Vec3{160,90,-216},kDefaultFov180);
    std::vector<Image8> expected;
    for(i64 t:{0,20,40,60,80,100}) {seek_frame(rig.e,t);expected.push_back(rig.capture(320));AUREA_CHECK(coverage(expected.back())>.05f);}
    Command begin;begin.type=CommandType::PlaybackScrubBegin;AUREA_CHECK(rig.e.apply_command(begin).ok());
    for(int n:{5,0,4,1,3,2,0,5}) {
        Command scrub;scrub.type=CommandType::PlaybackScrub;scrub.seek.time=tick_at(FrameIndex{n*20},30);
        AUREA_CHECK(rig.e.apply_command(scrub).ok());
        AUREA_CHECK(max_diff(expected[n],rig.capture(320))<=1);
    }
}
#endif

// Galaxy S22 (ANR): a captura da miniatura esperava até 4 s pelos frames de
// vídeo COM o lock de render preso; o surfaceDestroyed da thread principal
// ficava atrás dela (Input dispatching timed out). A espera agora solta o
// lock: soltar a superfície durante uma captura responde em milissegundos.
AUREA_TEST(Gpu, DetachSurfaceIsNotBlockedByAThumbnailCaptureWaitingForVideo) {
    AUREA_REQUIRE_GPU();
    SyntheticConfig cfg;
    cfg.width = 96;
    cfg.height = 54;
    cfg.frameCount = 300;
    cfg.decodeCostUs = 150'000;   // decoder lento: os primeiros pedidos ficam "faltando"
    cfg.pattern = SyntheticPattern::FrameGray;
    SyntheticFactory factory(cfg);
    Engine e;
    EngineConfig ec;
    ec.backend = new vk::Backend();
    ec.backendConfig.framesInFlight = 2;
    ec.mediaFactory = &factory;
    ec.workerCount = 2;
    ec.disableAutosave = true;
    AUREA_CHECK(e.initialize(ec).ok());
    AUREA_CHECK(e.new_project(320, 180, 30.0, "anr").ok());
    VideoImport imp;
    imp.sourcePath = "sintetico";
    imp.displayName = "clipe";
    AUREA_CHECK(e.import_video(imp).ok());
    int dummyWindow = 0;
    (void)e.attach_surface(&dummyWindow, 320, 180);   // sem janela real o backend pode recusar: irrelevante aqui
    std::atomic<bool> captureStarted{false};
    std::thread capture([&] {
        std::vector<u8> rgba;
        u32 w = 0, h = 0;
        captureStarted = true;
        (void)e.capture_frame_rgba(160, rgba, w, h);
    });
    while (!captureStarted) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    std::this_thread::sleep_for(std::chrono::milliseconds(30));   // a captura já está na espera pelos frames
    const auto t0 = std::chrono::steady_clock::now();
    e.detach_surface();
    const f64 detachMs = std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - t0).count();
    std::printf("    detach_surface durante a captura: %.1f ms\n", detachMs);
    AUREA_CHECK(detachMs < 500.0);   // antes: preso até a captura terminar (segundos)
    capture.join();
    e.shutdown();
}

#if defined(AUREA_TEST_VULKAN)
// =============================================================================
// Mapa de profundidade (IA): o efeito de verdade, num quadro renderizado.
// =============================================================================
namespace {
/// A imagem das prévias do app (2.0.0: pessoa no centro, perto; fundo escuro,
/// longe, nos cantos), RGBA8 reta.
bool depth_photo(ImagePixels& out) {
    const std::string path = std::string(AUREA_APP_PRESETS_DIR) + "/../previa_efeitos.jpg";
    std::ifstream f(path, std::ios::binary);
    if (!f) return false;
    const std::vector<u8> bytes((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    int w = 0, h = 0, c = 0;
    u8* px = stbi_load_from_memory(bytes.data(), static_cast<int>(bytes.size()), &w, &h, &c, 4);
    if (!px) return false;
    out.width = static_cast<u32>(w);
    out.height = static_cast<u32>(h);
    out.rgba.assign(px, px + static_cast<usize>(w) * h * 4);
    stbi_image_free(px);
    return true;
}
/// Média do valor CODIFICADO (o cinza que a pessoa vê) do canal vermelho.
f32 encoded_mean(const FloatImage& img, u32 x0, u32 y0, u32 x1, u32 y1) {
    f64 s = 0;
    for (u32 y = y0; y < y1; ++y) for (u32 x = x0; x < x1; ++x) s += srgb_encode(img.at(x, y)[0]);
    return static_cast<f32>(s / ((x1 - x0) * (y1 - y0)));
}
f32 depth_max_diff(const FloatImage& a, const FloatImage& b) {
    f32 worst = 0;
    for (usize i = 0; i < a.px.size() && i < b.px.size(); ++i) worst = std::max(worst, std::fabs(a.px[i] - b.px[i]));
    return worst;
}
}

// Qual lado é perto, NO QUADRO: a pessoa no centro (primeiro plano) sai claro e o fundo
// escuro; Inverter troca; Mistura 0 devolve a foto. AUREA_DEPTH_PNG=<pasta>
// grava o antes e o depois.
AUREA_TEST(Gpu, DepthMapEffectPaintsTheNearSideBright) {
    AUREA_REQUIRE_GPU();
    ImagePixels photo;
    AUREA_CHECK(depth_photo(photo));
    if (photo.rgba.empty()) return;
    Scene s(160, 160);
    const LayerId id = s.image(photo, 80, 80, 160.0f / static_cast<f32>(photo.width));
    const FloatImage before = s.render();
    s.add_effect(id, effect_keys::kDepthMap);
    ai::DepthMapService* svc = nullptr;
    (void)s.render(); // preview schedules the first map without blocking the renderer
    svc = gpu().renderer.depth_service();
    const FloatImage after = s.render(FrameIndex{0}, 1, true);
    AUREA_CHECK(svc != nullptr);
    const f32 person = encoded_mean(after, 60, 60, 100, 120);
    const f32 background = 0.5f * (encoded_mean(after, 0, 0, 20, 20) + encoded_mean(after, 140, 0, 160, 20));
    std::printf("    objeto %.2f fundo %.2f (0 preto, 1 branco)", person, background);
    AUREA_CHECK(person > background + 0.3f);
    // Um mapa é cinza.
    f32 chroma = 0;
    for (u32 y = 0; y < after.height; ++y) for (u32 x = 0; x < after.width; ++x) {
        const f32* p = after.at(x, y);
        chroma = std::max({chroma, std::fabs(p[0] - p[1]), std::fabs(p[1] - p[2])});
    }
    AUREA_CHECK(chroma < 1e-3f);
    if (const char* dir = std::getenv("AUREA_DEPTH_PNG"); dir && *dir) {
        AUREA_CHECK(write_png(std::string(dir) + "/depth_antes.png", before.encoded()));
        AUREA_CHECK(write_png(std::string(dir) + "/depth_depois.png", after.encoded()));
    }
    const u64 inferences = svc ? svc->stats().inferences : 0;

    s.comp->layer(id)->effects.back().params[1].constant = ParamValue::boolean(true);   // Inverter
    const FloatImage inverted = s.render();
    AUREA_CHECK(encoded_mean(inverted, 60, 60, 100, 120) + 0.3f
                < 0.5f * (encoded_mean(inverted, 0, 0, 20, 20) + encoded_mean(inverted, 140, 0, 160, 20)));
    s.comp->layer(id)->effects.back().params[1].constant = ParamValue::boolean(false);
    s.comp->layer(id)->effects.back().params[0].constant = ParamValue::scalar(0.0f);    // Mistura 0
    AUREA_CHECK(depth_max_diff(s.render(), before) < 1e-3f);
    s.comp->layer(id)->effects.back().params[0].constant = ParamValue::scalar(50.0f);
    const FloatImage half = s.render();
    const f32 mid = encoded_mean(half, 60, 60, 100, 120);
    AUREA_CHECK(mid > std::min(encoded_mean(before, 60, 60, 100, 120), person) - 0.02f);
    AUREA_CHECK(mid < std::max(encoded_mean(before, 60, 60, 100, 120), person) + 0.02f);
    // Três quadros a mais da mesma foto: a rede não rodou de novo.
    if (svc) AUREA_CHECK_EQ(svc->stats().inferences, inferences);
    // A rede solta os buffers Vulkan AGORA: o ncnn destrói o dispositivo dele
    // num atexit, antes do Gpu estático deste arquivo.
    gpu().renderer.release_project_resources();
}

AUREA_TEST(Gpu, SceneLightDirectionPreservesAlpha) {
    AUREA_REQUIRE_GPU();
    Scene scene(64, 64);
    scene.comp->set_transparent_background(true);
    const LayerId id = scene.image(uniform_image(64, 64, 140, 140, 140, 128), 32, 32);
    const FloatImage original = scene.render();
    EffectInstance& effect = scene.add_effect(id, effect_keys::kAreaDeepLight);
    effect.params[1].constant = ParamValue::scalar(100.f);
    effect.params[2].constant = ParamValue::scalar(-90.f);
    effect.params[6].constant = ParamValue::scalar(0.f);
    effect.params[11].constant = ParamValue::boolean(false);
    const FloatImage left = scene.render();
    effect.params[2].constant = ParamValue::scalar(90.f);
    const FloatImage right = scene.render(FrameIndex{0}, 1, true);
    const f32 originalAlpha = original.v(8, 32).w;
    std::printf("    key left %.4f / %.4f; key right %.4f / %.4f; source alpha %.4f\n",
                left.v(8, 32).x, left.v(55, 32).x, right.v(8, 32).x, right.v(55, 32).x, originalAlpha);
    AUREA_CHECK(left.v(8, 32).x > left.v(55, 32).x + .04f);
    AUREA_CHECK(right.v(55, 32).x > right.v(8, 32).x + .04f);
    AUREA_CHECK_NEAR(originalAlpha, 128.f / 255.0f, .002f);
    AUREA_CHECK_NEAR(left.v(8, 32).w, originalAlpha, .002f);
    AUREA_CHECK_NEAR(right.v(8, 32).w, originalAlpha, .002f);
    effect.params[0].constant = ParamValue::scalar(0.f);
    AUREA_CHECK(depth_max_diff(scene.render(), original) < 1e-3f);

    // A point light localizes even on a flat source when depth is unavailable.
    effect.params[area_light_param::kOutput].constant = ParamValue::scalar(static_cast<f32>(AreaLightOutput::Relight));
    effect.params[area_light_param::kLightType].constant = ParamValue::scalar(1.f);
    effect.params[area_light_param::kLightDistance].constant = ParamValue::scalar(.75f);
    effect.params[0].constant = ParamValue::scalar(100.f);
    effect.params[2].constant = ParamValue::scalar(-90.f);
    effect.params[3].constant = ParamValue::scalar(50.f);
    effect.params[4].constant = ParamValue::scalar(25.f);
    const FloatImage pointLeft = scene.render();
    effect.params[2].constant = ParamValue::scalar(90.f);
    const FloatImage pointRight = scene.render(FrameIndex{0}, 1, true);
    AUREA_CHECK(pointLeft.v(8, 32).x > pointLeft.v(55, 32).x + .1f);
    AUREA_CHECK(pointRight.v(55, 32).x > pointRight.v(8, 32).x + .1f);
    AUREA_CHECK_NEAR(pointLeft.v(8, 32).w, originalAlpha, .002f);
    AUREA_CHECK_NEAR(pointRight.v(55, 32).w, originalAlpha, .002f);

    // The exported PNG's encoded gray equals the original coverage.
    effect.params[area_light_param::kOutput].constant = ParamValue::scalar(static_cast<f32>(AreaLightOutput::Alpha));
    const FloatImage matte = scene.render();
    AUREA_CHECK_NEAR(matte.v(8, 32).w, 1.f, .002f);
    AUREA_CHECK_NEAR(matte.v(8, 32).x, Color::srgb_to_linear(originalAlpha), .002f);

    // A data pass does not tint the source or discard its coverage.
    effect.params[area_light_param::kOutput].constant = ParamValue::scalar(static_cast<f32>(AreaLightOutput::Roughness));
    const FloatImage roughness = scene.render();
    AUREA_CHECK_NEAR(roughness.v(8, 32).w, originalAlpha, .002f);
    AUREA_CHECK_NEAR(roughness.v(8, 32).x, Color::srgb_to_linear(.55f) * originalAlpha, .002f);
}

AUREA_TEST(Gpu, SceneLightDepthDiscontinuitiesPreservePlateEdges) {
    AUREA_REQUIRE_GPU();
    constexpr u32 size = ai::DepthEstimator::kSize;
    constexpr u32 mid = size / 2;
    constexpr u32 nearStart = 96;
    constexpr u32 nearEnd = 160;
    constexpr f32 nearDepth = .85f;
    constexpr f32 farDepth = .15f;
    constexpr f32 sourceAlpha = 128.f / 255.f;

    const auto renderDepth = [&](const auto& sampleDepth) {
        Scene scene(size, size);
        scene.comp->set_transparent_background(true);
        const LayerId id = scene.image(uniform_image(size, size, 140, 140, 140, 128), mid, mid);
        const AssetId assetId = scene.comp->layer(id)->source;
        const Asset* asset = scene.project.asset(assetId);
        auto map = std::make_shared<ai::DepthMap>();
        map->disparity.resize(static_cast<usize>(size) * size);
        for (u32 y = 0; y < size; ++y) {
            for (u32 x = 0; x < size; ++x) {
                map->disparity[static_cast<usize>(y) * size + x] = sampleDepth(x);
            }
        }
        const u64 sourceKey = Renderer::depth_source_key(assetId.pack(), *asset);
        gpu().renderer.depth_analysis_service()->store_image(
            Renderer::foreground_image_key(sourceKey, size, size), map);

        EffectInstance& light = scene.add_effect(id, effect_keys::kAreaDeepLight);
        light.params[1].constant = ParamValue::scalar(100.f);
        light.params[2].constant = ParamValue::scalar(-90.f);
        light.params[3].constant = ParamValue::scalar(40.f);
        light.params[4].constant = ParamValue::scalar(50.f);
        light.params[6].constant = ParamValue::scalar(15.f);
        light.params[area_light_param::kOutput].constant = ParamValue::scalar(static_cast<f32>(AreaLightOutput::Relight));
        light.params[area_light_param::kLightType].constant = ParamValue::scalar(1.f);
        light.params[area_light_param::kLightDistance].constant = ParamValue::scalar(.85f);
        light.params[area_light_param::kSpecular].constant = ParamValue::scalar(0.f);
        light.params[area_light_param::kDelight].constant = ParamValue::scalar(0.f);
        return scene.render(FrameIndex{0}, 1, true);
    };

    const FloatImage nearPlate = renderDepth([&](u32) { return nearDepth; });
    const FloatImage farPlate = renderDepth([&](u32) { return farDepth; });
    const FloatImage steps = renderDepth([&](u32 x) {
        return x >= nearStart && x < nearEnd ? nearDepth : farDepth;
    });
    // Match depth as well as image position to isolate the artificial rim
    // from the valid difference in falloff between the two planes.
    f32 worstRim = 0.f;
    for (u32 edge : {nearStart, nearEnd}) {
        for (u32 x = edge - 10; x < edge + 10; ++x) {
            const FloatImage& flat = x >= nearStart && x < nearEnd ? nearPlate : farPlate;
            const Vec4 pixel = steps.v(x, mid);
            worstRim = std::max(worstRim, std::fabs(pixel.x - flat.v(x, mid).x));
            AUREA_CHECK_NEAR(pixel.w, sourceAlpha, .002f);
        }
    }
    const FloatImage flatMid = renderDepth([](u32) { return .5f; });
    const FloatImage smooth = renderDepth([&](u32 x) {
        return std::clamp(.5f + .009f * (static_cast<f32>(x) - mid), 0.f, 1.f);
    });
    const f32 slopeResponse = smooth.v(mid, mid).x - flatMid.v(mid, mid).x;
    std::printf("    depth edge residual %.4f; interior slope response %.4f\n", worstRim, slopeResponse);
    AUREA_CHECK(worstRim < .035f);
    AUREA_CHECK(slopeResponse > .012f);
    AUREA_CHECK_NEAR(smooth.v(mid, mid).w, sourceAlpha, .002f);
    gpu().renderer.release_project_resources();
}

AUREA_TEST(Gpu, SceneLightCinematicLightsAreIndependent) {
    AUREA_REQUIRE_GPU();
    Scene scene(64, 64);
    scene.comp->set_transparent_background(true);
    ImagePixels pixels = uniform_image(64, 64, 146, 146, 146);
    for (u32 y = 0; y < 64; ++y) {
        for (u32 x = 0; x < 64; ++x) {
            if (x < 16 || x >= 48) pixels.rgba[(y * 64 + x) * 4 + 3] = 0;
        }
    }
    const LayerId id = scene.image(std::move(pixels), 32, 32);
    EffectInstance& effect = scene.add_effect(id, effect_keys::kAreaDeepLight);
    effect.params[area_light_param::kOutput].constant = ParamValue::scalar(static_cast<f32>(AreaLightOutput::Relight));
    effect.params[1].constant = ParamValue::scalar(0.f);  // principal
    effect.params[6].constant = ParamValue::scalar(40.f); // preenchimento
    effect.params[9].constant = ParamValue::scalar(0.f);  // contraste
    effect.params[11].constant = ParamValue::boolean(false);
    effect.params[area_light_param::kDelight].constant = ParamValue::scalar(0.f);
    const FloatImage baseline = scene.render(FrameIndex{0}, 1, true);

    effect.params[area_light_param::kRimIntensity].constant = ParamValue::scalar(120.f);
    effect.params[area_light_param::kRimAzimuth].constant = ParamValue::scalar(90.f);
    effect.params[area_light_param::kRimColor].constant = ParamValue::color(1.f, 0.f, 0.f, 1.f);
    const FloatImage rim = scene.render(FrameIndex{0}, 1, true);
    AUREA_CHECK(rim.v(47, 32).x > baseline.v(47, 32).x + .10f);
    AUREA_CHECK(near4(rim.v(32, 32), baseline.v(32, 32), .002f));
    AUREA_CHECK_NEAR(rim.v(47, 32).w, baseline.v(47, 32).w, .002f);
    AUREA_CHECK_NEAR(rim.v(48, 32).w, 0.f, .002f);

    effect.params[area_light_param::kRimIntensity].constant = ParamValue::scalar(0.f);
    effect.params[area_light_param::kSideIntensity].constant = ParamValue::scalar(120.f);
    effect.params[area_light_param::kSideElevation].constant = ParamValue::scalar(45.f);
    effect.params[area_light_param::kSideColor].constant = ParamValue::color(0.f, 0.f, 1.f, 1.f);
    const FloatImage side = scene.render(FrameIndex{0}, 1, true);
    AUREA_CHECK(side.v(32, 32).z > baseline.v(32, 32).z + .10f);
    AUREA_CHECK_NEAR(side.v(32, 32).x, baseline.v(32, 32).x, .002f);
    AUREA_CHECK_NEAR(side.v(47, 32).w, baseline.v(47, 32).w, .002f);

    effect.params[area_light_param::kSideIntensity].constant = ParamValue::scalar(0.f);
    AUREA_CHECK(depth_max_diff(scene.render(FrameIndex{0}, 1, true), baseline) < .002f);
}

AUREA_TEST(Gpu, SceneLightGeneratedPassesUseLocalMaterialEvidence) {
    AUREA_REQUIRE_GPU();
    constexpr u32 size = 128;
    Scene scene(size, size);
    scene.comp->set_transparent_background(true);
    ImagePixels plate = uniform_image(size, size, 190, 123, 65);
    for (u32 y = 0; y < size; ++y) {
        for (u32 x = 0; x < size; ++x) {
            std::array<u8, 3> rgb{190, 123, 65};
            if (x >= 16 && x < 20) rgb = {9, 8, 8};           // ink
            if (x >= 25 && x < 34) rgb = {133, 85, 43};        // same paint, in shadow
            if (x >= 48) rgb = {28, 58, 115};                 // another material
            if (x >= 80) rgb = {170, 170, 170};
            if (x >= 87 && x < 90 && y >= 31 && y < 34) rgb = {245, 245, 245};
            if (x >= 101) rgb = {245, 245, 245};              // flat white paint
            std::copy(rgb.begin(), rgb.end(), plate.rgba.begin() + (y * size + x) * 4);
        }
    }
    const LayerId id = scene.image(std::move(plate), size * .5f, size * .5f);
    const FloatImage original = scene.render(FrameIndex{0}, 1, true);
    EffectInstance& light = scene.add_effect(id, effect_keys::kAreaDeepLight);
    light.params[11].constant = ParamValue::boolean(false);
    light.params[area_light_param::kDelight].constant = ParamValue::scalar(100.f);
    const auto output = [&](AreaLightOutput mode) {
        light.params[area_light_param::kOutput].constant = ParamValue::scalar(static_cast<f32>(mode));
        return scene.render(FrameIndex{0}, 1, true);
    };
    const FloatImage legacy = output(AreaLightOutput::BaseColor);
    const f32 legacyGain = .92f / (.54f + .46f * .86f);
    AUREA_CHECK_NEAR(legacy.v(29, 52).x, original.v(29, 52).x * legacyGain, .002f);
    light.params[area_light_param::kIntrinsic].constant = ParamValue::boolean(true);
    const FloatImage albedo = output(AreaLightOutput::BaseColor);
    const Vec4 shadow = albedo.v(29, 52);
    const Vec4 originalShadow = original.v(29, 52);
    AUREA_CHECK(shadow.x > originalShadow.x + .08f);
    AUREA_CHECK_NEAR(shadow.y / shadow.x, originalShadow.y / originalShadow.x, .008f);
    AUREA_CHECK(near4(albedo.v(18, 52), original.v(18, 52), .002f));
    AUREA_CHECK(near4(albedo.v(51, 52), original.v(51, 52), .006f));

    const FloatImage specular = output(AreaLightOutput::Specular);
    const FloatImage roughness = output(AreaLightOutput::Roughness);
    const Vec4 glint = specular.v(88, 32);
    const Vec4 flat = specular.v(114, 32);
    AUREA_CHECK_NEAR(flat.x, Color::srgb_to_linear(.5f), .002f);
    AUREA_CHECK_NEAR(roughness.v(114, 32).x, Color::srgb_to_linear(.55f), .002f);
    AUREA_CHECK(glint.x > flat.x + .06f);
    AUREA_CHECK(roughness.v(88, 32).x < roughness.v(114, 32).x - .05f);
}

AUREA_TEST(Gpu, SceneLightUsesIndependentVfxMaps) {
    AUREA_REQUIRE_GPU();
    Scene scene(64, 64);
    scene.comp->set_transparent_background(true);
    ImagePixels baked = uniform_image(64, 64, 9, 32, 164);
    for (usize i = 0; i < baked.rgba.size() / 2; i += 4) {
        baked.rgba[i] = baked.rgba[i + 1] = baked.rgba[i + 2] = 0;
    }
    const LayerId plate = scene.image(std::move(baked), 32, 32);
    const FloatImage original = scene.render();

    const auto map = [&](u32 size, const auto& pixel) {
        ImagePixels data = uniform_image(size, size, 0, 0, 0);
        for (u32 y = 0; y < size; ++y) {
            for (u32 x = 0; x < size; ++x) {
                const auto rgb = pixel(x, y);
                std::copy(rgb.begin(), rgb.end(), data.rgba.begin() + (y * size + x) * 4);
            }
        }
        const LayerId id = scene.image(std::move(data), -128, -128);
        scene.comp->layer(id)->visible = false;
        return id;
    };
    const auto gray = [](u8 value) { return std::array<u8, 3>{value, value, value}; };
    const LayerId base = map(64, [](u32, u32) { return std::array<u8, 3>{202, 104, 54}; });
    // The two halves face opposite directions in the source +Y-up convention.
    const LayerId normals = map(64, [](u32, u32 y) { return std::array<u8, 3>{128, y < 32 ? u8{229} : u8{26}, 204}; });
    const LayerId flatNormals = map(64, [](u32, u32) { return std::array<u8, 3>{128, 128, 255}; });
    const LayerId roughness = map(64, [&](u32 x, u32) { return gray(x < 32 ? 64 : 220); });
    const LayerId specular = map(64, [&](u32, u32 y) { return gray(y < 32 ? 0 : 255); });
    const LayerId depth = map(64, [&](u32 x, u32) { return gray(x < 32 ? 230 : 25); });
    // Same coverage in the frame despite a different source resolution.
    const LayerId alpha = map(32, [&](u32 x, u32) { return gray(x < 8 ? 0 : (x < 16 ? 128 : 255)); });
    scene.comp->layer(alpha)->transform.opacity = 0.f;
    const LayerId metallic = map(64, [&](u32 x, u32) { return gray(x < 32 ? 0 : 255); });

    EffectInstance& light = scene.add_effect(plate, effect_keys::kAreaDeepLight);
    const auto scalar = [&](u32 index, f32 value) { light.params[index].constant = ParamValue::scalar(value); };
    const auto bind = [&](u32 index, LayerId id) {
        ParamValue value = ParamValue::scalar(id.valid() ? static_cast<f32>(id.index) : -1.f);
        value.ref = id.valid() ? id.pack() : 0;
        light.params[index].constant = value;
    };
    scalar(area_light_param::kOutput, static_cast<f32>(AreaLightOutput::VfxMaps));
    bind(area_light_param::kVfxBaseColor, base);
    AUREA_CHECK(depth_max_diff(scene.render(), original) < .002f);

    bind(area_light_param::kVfxNormals, normals);
    bind(area_light_param::kVfxAlpha, alpha);
    scalar(1, 85.f);  // key intensity
    scalar(2, 0.f);   // azimuth: top of the frame
    scalar(3, 25.f);  // elevation
    scalar(4, 0.f);   // softness
    light.params[5].constant = ParamValue::color(1.f, 1.f, 1.f, 1.f);
    scalar(6, 0.f);   // fill
    scalar(9, 0.f);   // contrast
    const FloatImage fromAbove = scene.render();
    const Vec4 lit = fromAbove.v(48, 16);
    AUREA_CHECK(lit.x > .30f && lit.z < .10f);
    AUREA_CHECK(lit.x > fromAbove.v(48, 48).x + .25f);
    AUREA_CHECK(near4(fromAbove.v(8, 16), Vec4{}, .002f));
    AUREA_CHECK(near4(fromAbove.v(24, 16), lit * (128.f / 255.f), .003f));
    AUREA_CHECK_NEAR(lit.w, 1.f, .002f);
    AUREA_CHECK(depth_max_diff(scene.render(FrameIndex{0}, 1, true), fromAbove) < .002f);

    scalar(2, 180.f);
    const FloatImage fromBelow = scene.render();
    AUREA_CHECK(fromBelow.v(48, 48).x > fromBelow.v(48, 16).x + .25f);
    scalar(0, 0.f);   // mix
    AUREA_CHECK(depth_max_diff(scene.render(), original) < .002f);
    scalar(0, 100.f);

    bind(area_light_param::kVfxAlpha, {});
    bind(area_light_param::kVfxNormals, flatNormals);
    bind(area_light_param::kVfxRoughness, roughness);
    bind(area_light_param::kVfxSpecular, specular);
    scalar(3, 90.f);
    const FloatImage highlights = scene.render();
    AUREA_CHECK(highlights.v(16, 48).x > highlights.v(16, 16).x + .16f);
    AUREA_CHECK(highlights.v(16, 48).x > highlights.v(48, 48).x + .16f);

    bind(area_light_param::kVfxMetallic, metallic);
    scalar(1, 0.f);
    scalar(6, 45.f);
    const FloatImage fill = scene.render();
    AUREA_CHECK(fill.v(16, 16).x > fill.v(47, 16).x + .10f);

    bind(area_light_param::kVfxMetallic, {});
    bind(area_light_param::kVfxDepth, depth);
    scalar(1, 35.f);
    scalar(6, 0.f);
    scalar(area_light_param::kLightType, 1.f);
    scalar(area_light_param::kLightDistance, .75f);
    const FloatImage depthLit = scene.render();
    light.params[area_light_param::kVfxInvertDepth].constant = ParamValue::boolean(true);
    const FloatImage inverseDepthLit = scene.render(FrameIndex{0}, 1, true);
    AUREA_CHECK(depthLit.v(16, 16).x > depthLit.v(47, 16).x + .08f);
    AUREA_CHECK(inverseDepthLit.v(47, 16).x > inverseDepthLit.v(16, 16).x + .08f);
}

AUREA_TEST(Gpu, SceneLightVfxVideoMatteFollowsItsLayerTime) {
    AUREA_REQUIRE_GPU();
    Scene scene(64, 64);
    scene.comp->set_transparent_background(true);
    const LayerId plate = scene.image(uniform_image(64, 64, 90, 38, 17), 32, 32);
    const LayerId base = scene.image(uniform_image(64, 64, 213, 121, 60), 32, 32);
    const LayerId normals = scene.image(uniform_image(64, 64, 128, 128, 255), 32, 32);
    scene.comp->layer(base)->visible = false;
    scene.comp->layer(normals)->visible = false;

    SyntheticConfig cfg;
    cfg.width = cfg.height = 64;
    cfg.pattern = SyntheticPattern::FrameGray;
    const LayerId matte = scene.video(cfg, 32, 32);
    scene.comp->layer(matte)->start = FrameIndex{10};
    // An NV12 input whose displayed gray level changes each source frame.
    const f32 earlyGray = srgb_encode(scene.render(FrameIndex{14}, 1, true).v(32, 32).x);
    const f32 lateGray = srgb_encode(scene.render(FrameIndex{32}, 1, true).v(32, 32).x);
    AUREA_CHECK(lateGray > earlyGray + .30f);

    scene.comp->layer(matte)->visible = false;
    EffectInstance& light = scene.add_effect(plate, effect_keys::kAreaDeepLight);
    light.params[area_light_param::kOutput].constant = ParamValue::scalar(static_cast<f32>(AreaLightOutput::VfxMaps));
    for (const auto& [index, id] : {std::make_pair(area_light_param::kVfxBaseColor, base),
                                   std::make_pair(area_light_param::kVfxNormals, normals),
                                   std::make_pair(area_light_param::kVfxAlpha, matte)}) {
        light.params[index].constant = ParamValue::scalar(static_cast<f32>(id.index));
        light.params[index].constant.ref = id.pack();
    }
    const f32 earlyCoverage = scene.render(FrameIndex{14}, 1, true).v(32, 32).w;
    const f32 lateCoverage = scene.render(FrameIndex{32}, 1, true).v(32, 32).w;
    AUREA_CHECK_NEAR(earlyCoverage, earlyGray, .006f);
    AUREA_CHECK_NEAR(lateCoverage, lateGray, .006f);
    AUREA_CHECK_NEAR(scene.render(FrameIndex{4}, 1, true).v(32, 32).w, 1.f, .002f);
}

AUREA_TEST(Gpu, SceneLightVfxDepthControlsFocusAndFog) {
    AUREA_REQUIRE_GPU();
    Scene scene(96, 64);
    ImagePixels pattern = uniform_image(96, 64, 20, 20, 20);
    ImagePixels depth = uniform_image(96, 64, 0, 0, 0);
    for (u32 y = 0; y < 64; ++y) {
        for (u32 x = 0; x < 96; ++x) {
            const usize i = (y * 96 + x) * 4;
            if (x % 2) pattern.rgba[i] = pattern.rgba[i + 1] = pattern.rgba[i + 2] = 157;
            if (x < 48) depth.rgba[i] = depth.rgba[i + 1] = depth.rgba[i + 2] = 255;
        }
    }
    const LayerId plate = scene.image(std::move(pattern), 48, 32);
    const LayerId map = scene.image(std::move(depth), 48, 32);
    scene.comp->layer(map)->visible = false;
    const auto inferences = [] {
        const auto* service = gpu().renderer.depth_service();
        return service ? service->stats().inferences : 0u;
    };
    const u64 initialInferences = inferences();
    const auto bindDepth = [&](EffectInstance& effect) {
        const ParameterRegistry& params = *gpu().effects.params(effect.type);
        const u32 sourceIndex = params.find("depth_source");
        const u32 invertIndex = params.find("depth_invert");
        if (sourceIndex >= effect.params.size() || invertIndex >= effect.params.size()) return kInvalidIndex;
        ParamValue source = ParamValue::scalar(static_cast<f32>(map.index));
        source.ref = map.pack();
        effect.params[sourceIndex].constant = source;
        return invertIndex;
    };

    EffectInstance& lens = scene.add_effect(plate, "aurea.ai.depth_field_reference");
    const u32 invertLens = bindDepth(lens);
    AUREA_CHECK(invertLens != kInvalidIndex);
    if (invertLens == kInvalidIndex) return;
    lens.params[1].constant = ParamValue::scalar(16.f);  // blur radius
    lens.params[2].constant = ParamValue::scalar(100.f); // focal thickness
    const auto contrast = [](const FloatImage& frame, u32 x) {
        return std::fabs(frame.v(x, 32).x - frame.v(x + 1, 32).x);
    };
    const FloatImage nearFocus = scene.render(FrameIndex{0}, 1, true);
    lens.params[invertLens].constant = ParamValue::boolean(true);
    const FloatImage farFocus = scene.render(FrameIndex{0}, 1, true);
    AUREA_CHECK(contrast(nearFocus, 24) > .24f && contrast(nearFocus, 72) < .04f);
    AUREA_CHECK(contrast(farFocus, 72) > .24f && contrast(farFocus, 24) < .04f);

    lens.enabled = false;
    EffectInstance& fogEffect = scene.add_effect(plate, "aurea.ai.fog_3d");
    const u32 invertFog = bindDepth(fogEffect);
    AUREA_CHECK(invertFog != kInvalidIndex);
    if (invertFog == kInvalidIndex) return;
    const FloatImage fogBehind = scene.render(FrameIndex{0}, 1, true);
    fogEffect.params[invertFog].constant = ParamValue::boolean(true);
    const FloatImage fogAhead = scene.render(FrameIndex{0}, 1, true);
    AUREA_CHECK(fogBehind.v(72, 32).x > fogBehind.v(24, 32).x + .40f);
    AUREA_CHECK(fogAhead.v(24, 32).x > fogAhead.v(72, 32).x + .40f);
    AUREA_CHECK_EQ(inferences(), initialInferences);
}

// 2.0.0: Torcer e Esfera da Lente somavam pixels da camada a uma coordenada de
// textura e espalhavam a imagem. O conteúdo só pode andar perto do próprio lugar.
AUREA_TEST(Gpu, LensTwistAndSphereStayInsideTheRadius) {
    AUREA_REQUIRE_GPU();
    ImagePixels ramp;
    ramp.width = ramp.height = 160;
    ramp.rgba.resize(160u * 160u * 4u);
    for (u32 y = 0; y < 160; ++y) for (u32 x = 0; x < 160; ++x) {
        u8* p = &ramp.rgba[(y * 160 + x) * 4];
        p[0] = static_cast<u8>(40 + x); p[1] = static_cast<u8>(40 + y); p[2] = 40; p[3] = 255;
    }
    Scene s(160, 160);
    const LayerId id = s.image(ramp, 80, 80);
    EffectInstance& lens = s.add_effect(id, effect_keys::kWarp);
    lens.params[2].constant = ParamValue::scalar(60.0f);   // Raio
    lens.params[3].constant = ParamValue::vec2(0.5f, 0.5f);
    const auto source = [](const FloatImage& img, u32 x, u32 y) {
        return Vec2{srgb_encode(img.at(x, y)[0]) * 255.0f - 40.0f, srgb_encode(img.at(x, y)[1]) * 255.0f - 40.0f};
    };
    // Esfera a 100 %: em 30 px (metade do raio) a amostra vem de 30 / cos(30°) = 34,6 px.
    lens.params[0].constant = ParamValue::scalar(3.0f);
    lens.params[1].constant = ParamValue::scalar(100.0f);
    const Vec2 sphere = source(s.render(), 110, 80);
    AUREA_CHECK(std::fabs(sphere.x - 114.6f) < 2.0f && std::fabs(sphere.y - 80.0f) < 2.0f);
    // Torcer 90°: a distância ao centro não muda e fora do raio nada se mexe.
    lens.params[0].constant = ParamValue::scalar(2.0f);
    lens.params[1].constant = ParamValue::scalar(90.0f);
    const FloatImage twisted = s.render();
    const Vec2 inner = source(twisted, 100, 80), outer = source(twisted, 150, 80);
    AUREA_CHECK(std::fabs(std::hypot(inner.x - 80.0f, inner.y - 80.0f) - 20.0f) < 2.0f);
    AUREA_CHECK(std::fabs(inner.y - 80.0f) > 10.0f);
    AUREA_CHECK(std::fabs(outer.x - 150.0f) < 2.0f && std::fabs(outer.y - 80.0f) < 2.0f);
}

// A prévia do catálogo usa a foto das prévias: o cartão mostra o mapa (cinza,
// pessoa clara; recorte centralizado), não a foto intacta. Sem foto, a cartela passa como está.
AUREA_TEST(Gpu, DepthMapCatalogPreviewShowsTheMapOfThePhoto) {
    AUREA_REQUIRE_GPU();
    Gpu& g = gpu();
    ImagePixels photo;
    AUREA_CHECK(depth_photo(photo));
    if (photo.rgba.empty()) return;
    g.renderer.set_effect_preview_source(photo.rgba, photo.width, photo.height);
    std::vector<u8> card;
    AUREA_CHECK(g.renderer.render_effect_preview(g.effects, effect_type_id(effect_keys::kDepthMap), 160, 100, card).ok());
    g.renderer.set_effect_preview_source({}, 0, 0);
    if (card.size() != static_cast<usize>(160) * 100 * 4) return;
    auto mean = [&](u32 x0, u32 y0, u32 x1, u32 y1) {
        f64 sum = 0;
        for (u32 y = y0; y < y1; ++y) for (u32 x = x0; x < x1; ++x) sum += card[(y * 160 + x) * 4];
        return static_cast<f32>(sum / ((x1 - x0) * (y1 - y0) * 255.0));
    };
    u32 colored = 0;
    for (usize i = 0; i < card.size(); i += 4)
        colored += std::abs(static_cast<int>(card[i]) - card[i + 1]) > 3 || std::abs(static_cast<int>(card[i + 1]) - card[i + 2]) > 3;
    const f32 person = mean(64, 30, 96, 90), corner = mean(0, 0, 12, 12);
    std::printf("    cartao: objeto %.2f canto %.2f, pixels coloridos %u", person, corner, colored);
    AUREA_CHECK_EQ(colored, 0u);
    AUREA_CHECK(person > corner + 0.3f);
    g.renderer.release_project_resources();
}

// Vídeo: o export espera o mapa do quadro; o preview do MESMO quadro usa o
// cache (a rede não roda de novo); um quadro novo no preview não bloqueia —
// o worker calcula e o render seguinte o usa.
AUREA_TEST(Gpu, DepthMapOnVideoRunsOncePerSourceFrame) {
    AUREA_REQUIRE_GPU();
    SyntheticConfig cfg;
    cfg.width = 128;
    cfg.height = 72;
    cfg.pattern = SyntheticPattern::MovingSquare;
    Scene s(128, 72);
    const LayerId id = s.video(cfg, 64, 36);
    const FloatImage plain = s.render(FrameIndex{5}, 1, true);
    s.add_effect(id, effect_keys::kDepthMap);
    const FloatImage exported = s.render(FrameIndex{5}, 1, true);
    ai::DepthMapService* svc = gpu().renderer.depth_service();
    AUREA_CHECK(svc != nullptr);
    if (!svc) return;
    const u64 base = svc->stats().inferences;
    AUREA_CHECK(base >= 1);
    AUREA_CHECK(depth_max_diff(plain, exported) > 0.05f);
    const FloatImage preview = s.render(FrameIndex{5}, 1, false);
    AUREA_CHECK_EQ(svc->stats().inferences, base);
    AUREA_CHECK(depth_max_diff(preview, exported) < 2e-3f);

    (void)gpu().renderer.take_incomplete();
    (void)s.render(FrameIndex{40}, 1, false);
    AUREA_CHECK(gpu().renderer.take_incomplete());   // agendado, não esperado
    // Desde be330d99a (1.1.6) o mapa de vídeo é estabilizado com os dois vizinhos: três quadros crus
    // (39, 40 e 41) passam pela rede e só então o mapa do 40 existe. Espera o pedido inteiro terminar.
    for (int i = 0; i < 2000 && svc->activity_state() == 1u; ++i)
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    AUREA_CHECK_EQ(svc->stats().inferences, base + 3);
    const FloatImage later = s.render(FrameIndex{40}, 1, false);
    AUREA_CHECK(!gpu().renderer.take_incomplete());
    AUREA_CHECK_EQ(svc->stats().inferences, base + 3);
    AUREA_CHECK(depth_max_diff(later, preview) > 1e-3f);   // outro quadro, outro mapa
    gpu().renderer.release_project_resources();
}

// No play a rede leva mais que um quadro: quando o mapa pedido fica pronto o
// preview já está noutro quadro. O efeito mostra o mapa pronto mais recente da
// fonte (atrasado) em vez de nunca aparecer.
AUREA_TEST(Gpu, DepthMapOnVideoShowsTheLatestReadyMapWhilePlaying) {
    AUREA_REQUIRE_GPU();
    gpu().renderer.release_project_resources();
    SyntheticConfig cfg;
    cfg.width = 128;
    cfg.height = 72;
    cfg.pattern = SyntheticPattern::MovingSquare;
    Scene s(128, 72);
    const LayerId id = s.video(cfg, 64, 36);
    const FloatImage plainA = s.render(FrameIndex{20}, 1, false);
    const FloatImage plainB = s.render(FrameIndex{26}, 1, false);
    s.add_effect(id, effect_keys::kDepthMap);
    (void)s.render(FrameIndex{20}, 1, false);          // pede o mapa do quadro 20
    ai::DepthMapService* svc = gpu().renderer.depth_service();
    AUREA_CHECK(svc != nullptr);
    if (!svc) return;
    // O pedido inteiro (três quadros crus desde be330d99a), não só a primeira passada da rede.
    for (int i = 0; i < 2000 && svc->activity_state() == 1u; ++i)
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    AUREA_CHECK_EQ(svc->activity_state(), 0u);
    AUREA_CHECK(svc->stats().inferences >= 3u);
    // O play já andou: o quadro 26 ainda não tem mapa, mas o do 20 está pronto.
    (void)gpu().renderer.take_incomplete();
    const FloatImage playing = s.render(FrameIndex{26}, 1, false);
    AUREA_CHECK(gpu().renderer.take_incomplete());     // o do 26 continua agendado
    AUREA_CHECK(depth_max_diff(playing, plainB) > 0.05f);
    (void)plainA;
    gpu().renderer.release_project_resources();
}
#endif

// -----------------------------------------------------------------------------
// Pacote de áudio: Forma de onda de áudio, Espectro de áudio (bandas) e Bolas.
// AUREA_FX_DUMP=<pasta> grava um PNG de cada um lá.
// -----------------------------------------------------------------------------
namespace {

void fx_dump_png(const char* name, const FloatImage& img) {
    const char* dir = std::getenv("AUREA_FX_DUMP");
    if (dir && *dir) (void)write_png(std::string(dir) + "/" + name + ".png", img.encoded());
}

/// Vídeo com senoide (L em `hz`, R no dobro) e o asset marcado com som.
LayerId tone_video(Scene& s, f64 hz, u32 w, u32 h, f64 bpm = 0.0) {
    SyntheticConfig cfg;
    cfg.width = w;
    cfg.height = h;
    cfg.audioRate = 48000;
    cfg.audioFreq = hz;
    cfg.audioSeconds = 10.0;
    cfg.audioBpm = bpm;
    const LayerId id = s.video(cfg, w * 0.5f, h * 0.5f);
    if (Asset* a = s.project.asset(s.comp->layer(id)->source)) {
        a->audio.channels = 2;
        a->audio.sampleRate = 48000;
        a->audio.sampleCount = FrameIndex{480000};
    }
    return id;
}

f32 alpha_sum(const FloatImage& img, u32 x0, u32 y0, u32 x1, u32 y1) {
    f32 a = 0.0f;
    for (u32 y = y0; y < y1 && y < img.height; ++y)
        for (u32 x = x0; x < x1 && x < img.width; ++x) a += img.v(x, y).w;
    return a;
}

} // namespace

AUREA_TEST(EffectPackGpu, AudioWaveformDrawsTheChosenLayersSound) {
    AUREA_REQUIRE_GPU();
    Scene s(128, 64);
    s.comp->set_transparent_background(true);
    const LayerId video = tone_video(s, 250.0, 128, 64);
    s.comp->layer(video)->visible = false;
    const LayerId host = s.solid(128, 64, Vec4{0, 0, 0, 1}, 64, 32);
    auto& fx = s.add_effect(host, effect_keys::kAudioWaveform);
    enum : u32 { kLayer = 0, kStart, kEnd, kSamples, kHeight, kDuration, kOffset, kThickness, kSoftness, kSeed,
                 kInside, kOutside, kChannel, kDisplay, kComposite };
    fx.params[kStart].constant = ParamValue::vec2(0.0f, 0.5f);
    fx.params[kEnd].constant = ParamValue::vec2(1.0f, 0.5f);
    fx.params[kSamples].constant = ParamValue::scalar(128.0f);
    fx.params[kHeight].constant = ParamValue::scalar(40.0f);        // 0,5 de amplitude → ±20 px
    fx.params[kDuration].constant = ParamValue::scalar(8.0f);       // 2 ciclos de 250 Hz
    fx.params[kThickness].constant = ParamValue::scalar(2.0f);
    fx.params[kSoftness].constant = ParamValue::scalar(0.0f);
    fx.params[kDisplay].constant = ParamValue::scalar(1.0f);        // linhas
    // Sem camada de áudio (o sólido não tem som): linha reta no caminho.
    const FloatImage flat = s.render(FrameIndex{30});
    AUREA_CHECK(all_finite(flat));
    AUREA_CHECK(alpha_sum(flat, 0, 30, 128, 34) > 100.0f);
    AUREA_CHECK(alpha_sum(flat, 0, 0, 128, 20) < 0.5f);
    // Apontando para o vídeo (canal esquerdo, 250 Hz): a senoide sobe e desce ~20 px.
    fx.params[kLayer].constant.ref = video.pack();
    fx.params[kChannel].constant = ParamValue::scalar(1.0f);
    const FloatImage wave = s.render(FrameIndex{30});
    AUREA_CHECK(all_finite(wave));
    AUREA_CHECK(alpha_sum(wave, 0, 10, 128, 16) > 3.0f);    // topos perto de y = 12
    AUREA_CHECK(alpha_sum(wave, 0, 48, 128, 54) > 3.0f);    // vales perto de y = 52
    AUREA_CHECK(alpha_sum(wave, 0, 0, 128, 8) < 0.5f);      // nada além da altura
    // O canal direito (500 Hz) cruza o caminho duas vezes mais que o esquerdo.
    auto crossings = [](const FloatImage& img) {
        u32 n = 0;
        for (u32 x = 0; x < img.width; ++x) if (img.v(x, 32).w > 0.5f) ++n;
        return n;
    };
    fx.params[kChannel].constant = ParamValue::scalar(2.0f);
    const FloatImage right = s.render(FrameIndex{30});
    AUREA_CHECK(crossings(right) > crossings(wave));
    // Digital e pontos também desenham; determinístico no mesmo quadro.
    for (const f32 mode : {0.0f, 2.0f}) {
        fx.params[kDisplay].constant = ParamValue::scalar(mode);
        const FloatImage img = s.render(FrameIndex{30});
        AUREA_CHECK(all_finite(img));
        AUREA_CHECK(alpha_sum(img, 0, 0, 128, 64) > 30.0f);
        AUREA_CHECK(max_abs_diff(s.render(FrameIndex{30}), img) < 1e-4f);
    }
    // Retrato para conferir a olho.
    Scene demo(480, 270);
    const LayerId dv = tone_video(demo, 110.0, 480, 270, 100.0);
    demo.comp->layer(dv)->visible = false;
    const LayerId bg = demo.solid(480, 270, Vec4{0.02f, 0.02f, 0.05f, 1}, 240, 135);
    auto& w = demo.add_effect(bg, effect_keys::kAudioWaveform);
    w.params[kLayer].constant.ref = dv.pack();
    w.params[kSamples].constant = ParamValue::scalar(300.0f);
    w.params[kHeight].constant = ParamValue::scalar(220.0f);
    w.params[kDuration].constant = ParamValue::scalar(60.0f);
    w.params[kThickness].constant = ParamValue::scalar(4.0f);
    w.params[kComposite].constant = ParamValue::boolean(true);
    fx_dump_png("10_forma_de_onda", demo.render(FrameIndex{36}));
}

AUREA_TEST(EffectPackGpu, SpectrumAnalyzerShowsTheToneBand) {
    AUREA_REQUIRE_GPU();
    Scene s(128, 64);
    s.comp->set_transparent_background(true);
    const LayerId video = tone_video(s, 1050.0, 128, 64);   // L 1050 Hz, R 2100 Hz
    s.comp->layer(video)->visible = false;
    const LayerId host = s.solid(128, 64, Vec4{0, 0, 0, 1}, 64, 32);
    auto& fx = s.add_effect(host, effect_keys::kAudioSpectrumAnalyzer);
    enum : u32 { kLayer = 0, kStart, kEnd, kPolar, kStartHz, kEndHz, kBands, kHeight, kDuration, kOffset, kThickness,
                 kSoftness, kInside, kOutside, kBlend, kHueInterp, kDynamicHue, kSymmetry, kDisplay, kSide,
                 kAveraging, kComposite };
    fx.params[kLayer].constant.ref = video.pack();
    fx.params[kStart].constant = ParamValue::vec2(0.0f, 0.95f);
    fx.params[kEnd].constant = ParamValue::vec2(1.0f, 0.95f);
    fx.params[kStartHz].constant = ParamValue::scalar(0.0f);
    fx.params[kEndHz].constant = ParamValue::scalar(3200.0f);
    fx.params[kBands].constant = ParamValue::scalar(16.0f);         // 200 Hz e 8 px por faixa
    fx.params[kHeight].constant = ParamValue::scalar(80.0f);        // mono 0,25 por tom → ~20 px
    fx.params[kDuration].constant = ParamValue::scalar(90.0f);
    fx.params[kThickness].constant = ParamValue::scalar(6.0f);
    fx.params[kSoftness].constant = ParamValue::scalar(0.0f);
    fx.params[kSide].constant = ParamValue::scalar(0.0f);           // só lado A (para cima)
    const FloatImage img = s.render(FrameIndex{30});
    AUREA_CHECK(all_finite(img));
    // 1050 Hz na faixa 5 (x ≈ 44), 2100 Hz na faixa 10 (x ≈ 84); a faixa 2 fica quieta.
    AUREA_CHECK(img.v(44, 55).w > 0.9f);
    AUREA_CHECK(img.v(84, 55).w > 0.9f);
    AUREA_CHECK(img.v(20, 55).w < 0.05f);
    AUREA_CHECK(img.v(44, 20).w < 0.05f);      // além da altura
    // Lados A e B espelham; polar desenha raios; tudo finito.
    fx.params[kSide].constant = ParamValue::scalar(2.0f);
    fx.params[kStart].constant = ParamValue::vec2(0.0f, 0.5f);
    fx.params[kEnd].constant = ParamValue::vec2(1.0f, 0.5f);
    const FloatImage both = s.render(FrameIndex{30});
    AUREA_CHECK(both.v(44, 26).w > 0.9f && both.v(44, 38).w > 0.9f);
    fx.params[kPolar].constant = ParamValue::boolean(true);
    fx.params[kStart].constant = ParamValue::vec2(0.5f, 0.5f);
    fx.params[kHueInterp].constant = ParamValue::scalar(180.0f);
    fx.params[kDynamicHue].constant = ParamValue::boolean(true);
    for (const f32 mode : {0.0f, 1.0f, 2.0f}) {
        fx.params[kDisplay].constant = ParamValue::scalar(mode);
        const FloatImage polar = s.render(FrameIndex{30});
        AUREA_CHECK(all_finite(polar));
        AUREA_CHECK(alpha_sum(polar, 0, 0, 128, 64) > 20.0f);
    }
    // Retrato: a fonte é um SÓLIDO com o Tom (quadrada de 110 Hz: os
    // harmônicos ímpares descendo 1/3, 1/5, 1/7...) — a camada de áudio sem
    // mídia nenhuma, escolhida pela referência.
    Scene demo(480, 270);
    const LayerId toneLayer = demo.solid(16, 16, Vec4{0, 0, 0, 1}, 8, 8);
    demo.comp->layer(toneLayer)->visible = false;
    demo.comp->layer(toneLayer)->end = FrameIndex{300};
    auto& tone = demo.add_effect(toneLayer, audio::fx_keys::kTone);
    tone.params[audio::fxp::kWaveform].constant = ParamValue::scalar(3.0f);
    tone.params[audio::fxp::kFreq1].constant = ParamValue::scalar(110.0f);
    for (u32 k = 1; k < 5; ++k) tone.params[audio::fxp::kFreq1 + k].constant = ParamValue::scalar(0.0f);
    tone.params[audio::fxp::kToneLevel].constant = ParamValue::scalar(60.0f);
    const LayerId bg = demo.solid(480, 270, Vec4{0.02f, 0.02f, 0.05f, 1}, 240, 135);
    auto& sp = demo.add_effect(bg, effect_keys::kAudioSpectrumAnalyzer);
    sp.params[kLayer].constant.ref = toneLayer.pack();
    sp.params[kStart].constant = ParamValue::vec2(0.05f, 0.8f);
    sp.params[kEnd].constant = ParamValue::vec2(0.95f, 0.8f);
    sp.params[kEndHz].constant = ParamValue::scalar(2000.0f);
    sp.params[kBands].constant = ParamValue::scalar(96.0f);
    sp.params[kHeight].constant = ParamValue::scalar(260.0f);
    sp.params[kThickness].constant = ParamValue::scalar(3.0f);
    sp.params[kSide].constant = ParamValue::scalar(0.0f);
    sp.params[kHueInterp].constant = ParamValue::scalar(270.0f);
    sp.params[kComposite].constant = ParamValue::boolean(true);
    const FloatImage spectrum = demo.render(FrameIndex{33});
    // O Tom do sólido chega ao espectro: a fundamental (110 Hz, faixa 5) sobe.
    AUREA_CHECK(alpha_sum(spectrum, 0, 0, 480, 270) > 200.0f);
    fx_dump_png("11_espectro_de_audio", spectrum);
}

AUREA_TEST(EffectPackGpu, BallGridTurnsTheLayerIntoShadedBalls) {
    AUREA_REQUIRE_GPU();
    Scene s(64, 64);
    s.comp->set_transparent_background(true);
    const LayerId id = s.image(quadrants(64, 64), 32, 32);
    auto& fx = s.add_effect(id, effect_keys::kBallGrid);
    enum : u32 { kScatter = 0, kAxis, kRotation, kTwistProperty, kTwistAngle, kSpacing, kBallSize,
                 kInstabilityState, kInstability };
    fx.params[kSpacing].constant = ParamValue::scalar(8.0f);
    const FloatImage balls = s.render();
    AUREA_CHECK(all_finite(balls));
    // Centro de uma célula: a bola, com a cor do quadrante (vermelho em cima
    // à esquerda, sombreada); o canto da célula fica vazio.
    const Vec4 c = balls.v(12, 12);
    AUREA_CHECK(c.w > 0.95f && c.x > 0.3f && c.y < 0.15f);
    AUREA_CHECK(balls.v(16, 16).w < 0.2f);
    // Sombreado: o lado da luz (em cima à esquerda) mais claro que o oposto.
    AUREA_CHECK(balls.v(10, 10).x > balls.v(14, 14).x);
    // Girar 180° no eixo X vira a grade de cabeça para baixo: em cima à
    // esquerda passa a ser o azul de baixo.
    fx.params[kRotation].constant = ParamValue::scalar(180.0f);
    const FloatImage flipped = s.render();
    AUREA_CHECK(flipped.v(12, 12).z > 0.3f && flipped.v(12, 12).x < 0.15f);
    // Dispersão e instabilidade mexem nas bolas; tamanho 0 apaga.
    fx.params[kRotation].constant = ParamValue::scalar(0.0f);
    fx.params[kScatter].constant = ParamValue::scalar(6.0f);
    AUREA_CHECK(max_abs_diff(s.render(), balls) > 0.2f);
    fx.params[kScatter].constant = ParamValue::scalar(0.0f);
    fx.params[kInstability].constant = ParamValue::scalar(4.0f);
    fx.params[kInstabilityState].constant = ParamValue::scalar(90.0f);
    AUREA_CHECK(max_abs_diff(s.render(), balls) > 0.2f);
    fx.params[kInstability].constant = ParamValue::scalar(0.0f);
    fx.params[kTwistAngle].constant = ParamValue::scalar(120.0f);
    fx.params[kAxis].constant = ParamValue::scalar(1.0f);
    AUREA_CHECK(max_abs_diff(s.render(), balls) > 0.2f);
    fx.params[kTwistAngle].constant = ParamValue::scalar(0.0f);
    fx.params[kBallSize].constant = ParamValue::scalar(0.0f);
    AUREA_CHECK(alpha_sum(s.render(), 0, 0, 64, 64) < 0.5f);
    Scene demo(480, 270);
    const LayerId photo = demo.image(reference_image(480, 270), 240, 135);
    auto& b = demo.add_effect(photo, effect_keys::kBallGrid);
    b.params[kSpacing].constant = ParamValue::scalar(10.0f);
    b.params[kAxis].constant = ParamValue::scalar(6.0f);
    b.params[kRotation].constant = ParamValue::scalar(20.0f);
    b.params[kTwistProperty].constant = ParamValue::scalar(4.0f);
    b.params[kTwistAngle].constant = ParamValue::scalar(40.0f);
    b.params[kScatter].constant = ParamValue::scalar(6.0f);
    fx_dump_png("12_bolas", demo.render());
}

// -----------------------------------------------------------------------------
// Particular: o sistema de partículas do app antigo (efeito
// aurea.generate.particular) é o que a interface cria. Cada preset desenha,
// o quadro é função do tempo (ida e volta idênticas) e uma camada antiga
// vira Particular pelo preset, sem perder a camada.
// -----------------------------------------------------------------------------
AUREA_TEST(Gpu, ParticularLayerPresetsDrawDeterministically) {
    AUREA_REQUIRE_GPU();
    auto seekTo = [](Engine& e, i64 f) {
        Command c;
        c.type = CommandType::PlaybackSeek;
        c.seek.time = tick_at(FrameIndex{f}, 30.0);
        AUREA_CHECK(e.apply_command(c).ok());
    };
    std::vector<Image8> shots;
    for (u32 preset = 0; preset < particular::kPresetCount; ++preset) {
        Scene3DRig rig(320, 180);
        auto id = rig.e.add_particles(particular::kPresetBase + preset);
        AUREA_CHECK(id.ok());
        if (!id.ok()) return;
        f32 p[70]{};
        AUREA_CHECK(rig.e.query_particles(*id, p));
        AUREA_CHECK_EQ(static_cast<u32>(p[0]), static_cast<u32>(ParticleEmitter::Particular));
        seekTo(rig.e, 30);
        const Image8 a = rig.capture(320);
        seekTo(rig.e, 75);
        (void)rig.capture(320);
        seekTo(rig.e, 30);
        const Image8 b = rig.capture(320);
        u32 worst = 0;
        for (usize i = 0; i < a.rgba.size() && i < b.rgba.size(); ++i)
            worst = std::max<u32>(worst, static_cast<u32>(std::abs(a.rgba[i] - b.rgba[i])));
        const f32 cov = coverage(a);
        std::printf("    particular preset %u: cobertura %.4f, ida e volta %u\n", preset, cov, worst);
        AUREA_CHECK(cov > 0.0005f);
        AUREA_CHECK(worst == 0);
        if (const char* dir = std::getenv("AUREA_FX_DUMP"); dir && *dir)
            (void)write_png(std::string(dir) + "/particular_" + std::to_string(preset) + ".png", a);
        shots.push_back(a);
    }
    // Presets diferentes, quadros diferentes.
    for (usize i = 1; i < shots.size(); ++i) AUREA_CHECK(shots[i].rgba != shots[0].rgba);

    // Camada antiga (Particle World) → Particular pelo preset: mesma camada,
    // motor novo.
    Scene3DRig rig(320, 180);
    auto old = rig.e.add_particles(10);
    AUREA_CHECK(old.ok());
    if (!old.ok()) return;
    AUREA_CHECK(rig.e.apply_particle_preset(*old, particular::kPresetBase + 3));
    f32 p[70]{};
    AUREA_CHECK(rig.e.query_particles(*old, p));
    AUREA_CHECK_EQ(static_cast<u32>(p[0]), static_cast<u32>(ParticleEmitter::Particular));
    seekTo(rig.e, 30);
    AUREA_CHECK(coverage(rig.capture(320)) > 0.0005f);
}

// =============================================================================
// Animadores de camada, ajuste só na camada de baixo e comprimento do rastro
// (recursos do app antigo, avaliados no motor: prévia = export)
// =============================================================================
AUREA_TEST(Gpu, MoneyParticlesBlurInTheirThreeDPath) {
    // 1.2.6 (Discord, 3D Money Particle sem motion blur): a chave da camada e a
    // da composição borram a queda e o giro das notas, na prévia e no export.
    AUREA_REQUIRE_GPU();
    Scene3DRig rig(320, 180);
    const auto id = rig.e.add_particles(19);
    AUREA_CHECK(id.ok());
    if (!id.ok()) return;
    seek_frame(rig.e, 45);
    auto* comp = current_comp(rig.e);
    for (const bool preview : {false, true}) {
        const auto shot = [&](bool on) {
            comp->motion_blur().enabled = on;
            comp->layer(LayerId::unpack(*id))->motionBlur = on;
            seek_frame(rig.e, 44);
            seek_frame(rig.e, 45);
            return rig.capture(320, preview);
        };
        const Image8 sharp = shot(false), blurred = shot(true);
        u64 changed = 0;
        for (usize i = 0; i + 3 < std::min(sharp.rgba.size(), blurred.rgba.size()); i += 4)
            changed += std::abs(sharp.rgba[i] - blurred.rgba[i]) > 12;
        std::printf("    dinheiro %s: cobertura %.4f -> %.4f, pixels mudados %llu\n", preview ? "previa" : "export",
                    coverage(sharp), coverage(blurred), static_cast<unsigned long long>(changed));
        AUREA_CHECK(coverage(sharp) > 0.005f);
        AUREA_CHECK_MSG(coverage(blurred) > coverage(sharp) * 1.02f, "as notas deviam deixar rastro");
        AUREA_CHECK(changed > 300);
        if (const char* dir = std::getenv("AUREA_FX_DUMP"); dir && *dir) {
            const std::string base = std::string(dir) + (preview ? "/dinheiro_previa_" : "/dinheiro_export_");
            (void)write_png(base + "sem.png", sharp);
            (void)write_png(base + "com.png", blurred);
        }
    }
}

AUREA_TEST(Gpu, MoneyParticlesBlurWithTheMovingCamera) {
    // O caso do print do Discord: as outras partículas viram riscos com a câmera
    // andando e as notas ficavam nítidas. Sozinhas, com efeito e com vizinho 3D.
    AUREA_REQUIRE_GPU();
    const char* const cases[] = {"sozinha", "com brilho", "com particulas ao lado"};
    for (u32 mode = 0; mode < 3; ++mode) {
        Scene3DRig rig(320, 180);
        const auto id = rig.e.add_particles(19);
        AUREA_CHECK(id.ok());
        if (!id.ok()) return;
        if (mode == 1) {
            Command add{};
            add.type = CommandType::EffectAdd;
            add.effect_add.layer = LayerId::unpack(*id);
            add.effect_add.effectType = effect_type_id(effect_keys::kGlow);
            add.effect_add.index = kInvalidIndex;
            AUREA_CHECK(rig.e.apply_command(add).ok());
        }
        u64 other = 0;
        if (mode == 2) { const auto p = rig.e.add_particles(particular::kPresetBase + 6); AUREA_CHECK(p.ok()); other = p.ok() ? *p : 0; }
        const auto cam = rig.e.add_camera();
        AUREA_CHECK(cam.ok());
        seek_frame(rig.e, 45);
        auto* comp = current_comp(rig.e);
        Layer* camera = comp->layer(LayerId::unpack(*cam));
        const f32 x = camera->transform.position.x;
        camera->tracks.get_or_create(TrackProperty::PositionX).set(FrameIndex{40}, x - 400.0f);
        camera->tracks.get_or_create(TrackProperty::PositionX).set(FrameIndex{50}, x + 400.0f);
        for (const bool preview : {false, true}) {
            const auto shot = [&](bool on) {
                comp->motion_blur().enabled = on;
                comp->layer(LayerId::unpack(*id))->motionBlur = on;
                if (other) comp->layer(LayerId::unpack(other))->motionBlur = on;
                seek_frame(rig.e, 44);
                seek_frame(rig.e, 45);
                return rig.capture(320, preview);
            };
            const Image8 sharp = shot(false), blurred = shot(true);
            // Borda vertical por linha: a câmera anda 40 px por quadro e o borrão a apaga.
            const auto edges = [](const Image8& im) {
                f64 sum = 0;
                for (u32 y = 0; y < im.height; ++y) for (u32 px = 1; px < im.width; ++px) {
                    const usize i = (static_cast<usize>(y) * im.width + px) * 4;
                    const f64 d = static_cast<f64>(im.rgba[i + 1]) - im.rgba[i - 3];
                    sum += d * d;
                }
                return sum;
            };
            const f64 keep = edges(blurred) / std::max(1.0, edges(sharp));
            std::printf("    dinheiro com camera, %s, %s: borda que sobra %.3f\n", cases[mode], preview ? "previa" : "export", keep);
            AUREA_CHECK_MSG(keep < 0.35, cases[mode]);
            if (const char* dir = std::getenv("AUREA_FX_DUMP"); dir && *dir) {
                const std::string base = std::string(dir) + "/camera_" + std::to_string(mode) + (preview ? "_previa_" : "_export_");
                (void)write_png(base + "sem.png", sharp);
                (void)write_png(base + "com.png", blurred);
            }
        }
    }
}

AUREA_TEST(Gpu, LayerAnimatorEntryMovesAndFadesTheWholeLayer) {
    AUREA_REQUIRE_GPU();
    Scene s(64, 64);
    const LayerId id = s.solid(16, 16, Vec4{1, 1, 1, 1}, 32, 32);   // x 24..40
    s.comp->layer(id)->end = FrameIndex{120};
    const FloatImage still = s.render(FrameIndex{60});
    Layer* l = s.comp->layer(id);
    LayerAnimator a;
    a.ease = 0;
    a.fromOpacity = 0.0f;
    a.fromPosX = -10.0f;
    l->layerAnimators.push_back(a);
    Track& p = l->tracks.get_or_create(TrackProperty::LayerAnimParam, 0, 0 /* progresso */);
    (void)p.set(FrameIndex{0}, 0.0f);
    (void)p.set(FrameIndex{30}, 100.0f);
    const FloatImage f0 = s.render(FrameIndex{0});
    AUREA_CHECK(f0.v(32, 32).x < 0.004f);   // opacidade 0
    const FloatImage f15 = s.render(FrameIndex{15});   // meio: 50 %, 5 px à esquerda (x 19..35)
    std::printf("    meio: dentro %.3f, borda que saiu %.3f\n", f15.v(21, 32).x, f15.v(38, 32).x);
    AUREA_CHECK(near4(f15.v(21, 32), Vec4{0.5f, 0.5f, 0.5f, 1}, 0.02f));
    AUREA_CHECK(f15.v(38, 32).x < 0.004f);
    const FloatImage f60 = s.render(FrameIndex{60});
    f32 worst = 0.0f;
    for (usize i = 0; i < f60.px.size() && i < still.px.size(); ++i) worst = std::max(worst, std::fabs(f60.px[i] - still.px[i]));
    AUREA_CHECK(worst <= 1e-5f);   // depois da entrada: exatamente a camada parada
    // Desligado = nenhuma diferença, em qualquer quadro.
    l->layerAnimators[0].enabled = false;
    const FloatImage off = s.render(FrameIndex{0});
    worst = 0.0f;
    for (usize i = 0; i < off.px.size() && i < still.px.size(); ++i) worst = std::max(worst, std::fabs(off.px[i] - still.px[i]));
    AUREA_CHECK(worst <= 1e-5f);
}

AUREA_TEST(Gpu, AdjustmentScopeOnlyTheLayerBelow) {
    AUREA_REQUIRE_GPU();
    const Vec3 a = lin3(0.4f, 0.3f, 0.2f), c = lin3(0.2f, 0.25f, 0.3f);
    Scene s(64, 64);
    s.solid(64, 64, Vec4{0.4f, 0.3f, 0.2f, 1}, 32, 32);                 // fundo (NÃO afetado)
    s.solid(16, 16, Vec4{0.2f, 0.25f, 0.3f, 1}, 16, 16);                // logo abaixo do ajuste
    const LayerId adj = s.solid(8, 8, Vec4{1, 0, 1, 1}, 4, 4);
    s.comp->layer(adj)->adjustment = true;
    s.comp->layer(adj)->adjustmentScope = 1;
    s.add_effect(adj, effect_keys::kExposure).params[0].constant.v[0] = 1.0f;   // ×2 linear
    const FloatImage img = s.render();
    std::printf("    camada de baixo %.4f (esperado %.4f), fundo %.4f (esperado %.4f)\n", img.v(16, 16).x, c.x * 2, img.v(48, 48).x, a.x);
    AUREA_CHECK(near4(img.v(16, 16), Vec4{c.x * 2, c.y * 2, c.z * 2, 1}, 0.006f));
    AUREA_CHECK(near4(img.v(48, 48), Vec4{a.x, a.y, a.z, 1}, 0.004f));
    // Todas abaixo (o padrão de sempre): o fundo também.
    s.comp->layer(adj)->adjustmentScope = 0;
    const FloatImage all = s.render();
    AUREA_CHECK(near4(all.v(48, 48), Vec4{a.x * 2, a.y * 2, a.z * 2, 1}, 0.006f));
}

// Escopo 2 (a lista marcada do app antigo): só as camadas escolhidas, em
// qualquer altura abaixo do ajuste — nem o fundo nem a vizinha de cima.
AUREA_TEST(Gpu, AdjustmentScopeOnlyTheChosenLayers) {
    AUREA_REQUIRE_GPU();
    const Vec3 a = lin3(0.4f, 0.3f, 0.2f), c = lin3(0.2f, 0.25f, 0.3f), b = lin3(0.3f, 0.2f, 0.1f);
    Scene s(64, 64);
    s.solid(64, 64, Vec4{0.4f, 0.3f, 0.2f, 1}, 32, 32);                          // fundo
    const LayerId chosen = s.solid(16, 16, Vec4{0.2f, 0.25f, 0.3f, 1}, 16, 16);   // escolhida
    s.solid(16, 16, Vec4{0.3f, 0.2f, 0.1f, 1}, 48, 16);                          // logo abaixo, NÃO escolhida
    const LayerId adj = s.solid(8, 8, Vec4{1, 0, 1, 1}, 4, 4);
    s.comp->layer(adj)->adjustment = true;
    s.comp->layer(adj)->adjustmentScope = 2;
    s.comp->layer(adj)->adjustmentTargets = {chosen};
    s.add_effect(adj, effect_keys::kExposure).params[0].constant.v[0] = 1.0f;   // ×2 linear
    const FloatImage img = s.render();
    std::printf("    escolhida %.4f (esperado %.4f), vizinha %.4f (esperado %.4f), fundo %.4f\n", img.v(16, 16).x, c.x * 2,
                img.v(48, 16).x, b.x, img.v(48, 48).x);
    AUREA_CHECK(near4(img.v(16, 16), Vec4{c.x * 2, c.y * 2, c.z * 2, 1}, 0.006f));
    AUREA_CHECK(near4(img.v(48, 16), Vec4{b.x, b.y, b.z, 1}, 0.004f));
    AUREA_CHECK(near4(img.v(48, 48), Vec4{a.x, a.y, a.z, 1}, 0.004f));
    // Lista vazia: nada muda.
    s.comp->layer(adj)->adjustmentTargets.clear();
    const FloatImage none = s.render();
    AUREA_CHECK(near4(none.v(16, 16), Vec4{c.x, c.y, c.z, 1}, 0.004f));
}

AUREA_TEST(Gpu, MotionBlurLengthScalesOnlyThisLayersTrail) {
    AUREA_REQUIRE_GPU();
    auto trail = [](f32 length) {
        Scene s(96, 48);
        const LayerId id = s.solid(8, 8, Vec4{1, 1, 1, 1}, 20, 24);
        Layer* l = s.comp->layer(id);
        Track& x = l->tracks.get_or_create(TrackProperty::PositionX);
        (void)x.set(FrameIndex{0}, 20.0f);
        (void)x.set(FrameIndex{10}, 80.0f);   // 6 px por quadro
        l->motionBlur = true;
        l->transform.motionBlurAmount = length;
        MotionBlurSettings& mb = s.comp->motion_blur();
        mb.enabled = true;
        mb.shutterAngle = 180.0f;
        mb.samples = 16;
        mb.previewSamples = 16;
        const FloatImage img = s.render(FrameIndex{5}, 1, true);
        u32 lit = 0;
        for (u32 xx = 0; xx < img.width; ++xx) lit += img.v(xx, 24).x > 0.01f ? 1u : 0u;
        return lit;
    };
    const u32 none = trail(0.0f), one = trail(1.0f), two = trail(2.0f);
    std::printf("    rastro: 0x %u px, 1x %u px, 2x %u px\n", none, one, two);
    AUREA_CHECK(none >= 7 && none <= 9);    // sem rastro: o quadrado
    AUREA_CHECK(one >= none + 2);           // obturador de 180°: ~3 px a mais
    AUREA_CHECK(two >= one + 2);            // o dobro do rastro
}

AUREA_TEST(Gpu, GroupCameraPassThroughLetsTheOuterCameraReachInside) {
    AUREA_REQUIRE_GPU();
    // Um quadrado 3D visto por uma câmera ativa aproximada e girada: direto na
    // composição, dentro de um grupo com a câmera atravessando e num grupo
    // fechado (a câmera padrão lá dentro, o grupo chapado aqui fora).
    auto build = [](bool grouped, bool through) {
        Scene s(128, 72);
        const LayerId cam = s.comp->add_layer(LayerKind::Camera, "camera");
        Layer* c = s.comp->layer(cam);
        c->start = FrameIndex{0};
        c->end = s.comp->duration();
        c->transform.anchor = Vec3{0, 0, 0};
        c->transform.position = Vec3{64, 36, -90};
        c->transform.rotation = Vec3{0, 12, 0};
        c->camera.fov = 50.0f;
        c->camera.active = true;
        Composition* target = s.comp;
        if (grouped) {
            Timeline& tl = s.project.timeline();
            const CompositionId cid = tl.create_composition("grupo", 128, 72, 30.0);
            s.comp = tl.composition(tl.root());   // a criação pode ter realocado
            target = tl.composition(cid);
            target->set_duration(FrameIndex{300});
            target->set_transparent_background(true);
            target->set_nesting_depth(1);
            const LayerId g = s.comp->add_layer(LayerKind::Composition, "grupo");
            Layer* gl = s.comp->layer(g);
            gl->nested.composition = cid;
            gl->start = FrameIndex{0};
            gl->end = FrameIndex{300};
            gl->transform.anchor = Vec3{64, 36, 0};
            gl->transform.position = Vec3{64, 36, 0};
            gl->nested.cameraPassThrough = through;
        }
        const LayerId q = target->add_layer(LayerKind::Shape, "quadrado");
        Layer* ql = target->layer(q);
        ql->start = FrameIndex{0};
        ql->end = FrameIndex{300};
        ql->shape.bounds = Rect{0, 0, 32, 32};
        ql->shape.fillColor = Vec4{1, 1, 1, 1};
        ql->transform.anchor = Vec3{16, 16, 0};
        ql->transform.position = Vec3{64, 36, 0};
        ql->threeD = true;
        return s.render(FrameIndex{0});
    };
    const FloatImage direct = build(false, false);
    const FloatImage through = build(true, true);
    const FloatImage sealed = build(true, false);
    auto diff = [](const FloatImage& a, const FloatImage& b) {
        f32 worst = 0.0f;
        for (usize i = 0; i < a.px.size() && i < b.px.size(); ++i) worst = std::max(worst, std::fabs(a.px[i] - b.px[i]));
        return worst;
    };
    u32 lit = 0;
    for (usize i = 0; i < direct.px.size(); i += 4) lit += direct.px[i] > 0.5f ? 1u : 0u;
    std::printf("    direto %u px acesos; atravessa x direto %.4f; fechado x direto %.4f\n", lit, diff(through, direct), diff(sealed, direct));
    AUREA_CHECK(lit > 200);
    AUREA_CHECK(diff(through, direct) < 0.02f);   // a câmera de fora vê o quadrado de dentro
    AUREA_CHECK(diff(sealed, direct) > 0.3f);     // fechado: outra imagem
}

// Particular em 3D: girar a camada gira o ESPAÇO das partículas (emissor e
// física), não a folha. Uma folha girada 90° em Y ou X ficaria de perfil e
// sumiria; as partículas continuam de frente para a câmera e o quadro muda
// de forma (o fogo de lado).
AUREA_TEST(Gpu, ParticularLayerRotationIsThreeDimensional) {
    AUREA_REQUIRE_GPU();
    auto shot = [](f32 rx, f32 ry, i64 frame) {
        Scene3DRig rig(320, 180);
        auto id = rig.e.add_particles(particular::kPresetBase + 3);   // fogo
        AUREA_CHECK(id.ok());
        if (!id.ok()) return Image8{};
        Layer* l = current_comp(rig.e)->layer(LayerId::unpack(*id));
        l->transform.rotation.x = rx;
        l->transform.rotation.y = ry;
        seek_frame(rig.e, frame);
        return rig.capture(320);
    };
    const Image8 flat = shot(0, 0, 30);
    const Image8 turnedY = shot(0, 90, 30);
    const Image8 turnedX = shot(90, 0, 30);
    const f32 c0 = coverage(flat), cy = coverage(turnedY), cx = coverage(turnedX);
    const Box8 b0 = lit_box(flat), by = lit_box(turnedY), bx = lit_box(turnedX);
    std::printf("    particular 3D: cobertura 0°=%.4f Y90=%.4f X90=%.4f; caixa 0° %ux%u, Y90 %ux%u, X90 %ux%u\n",
                c0, cy, cx, b0.w(), b0.h(), by.w(), by.h(), bx.w(), bx.h());
    // A folha girada sumiria de perfil; as partículas continuam visíveis.
    AUREA_CHECK(cy > 0.0005f && cx > 0.0005f);
    // E o quadro é outro: o emissor largo em X fica de perfil em Y90, e em
    // X90 o jato vem na direção da câmera (as chamas perto dela crescem pela
    // perspectiva e cobrem bem mais do quadro).
    AUREA_CHECK(turnedY.rgba != flat.rgba);
    AUREA_CHECK(turnedX.rgba != flat.rgba);
    AUREA_CHECK(cx > c0 * 1.5f);
    if (const char* dir = std::getenv("AUREA_FX_DUMP"); dir && *dir) {
        (void)write_png(std::string(dir) + "/particular_rot_0.png", flat);
        (void)write_png(std::string(dir) + "/particular_rot_y90.png", turnedY);
        (void)write_png(std::string(dir) + "/particular_rot_x90.png", turnedX);
    }
    // Determinístico com rotação: o mesmo quadro de novo.
    AUREA_CHECK(shot(0, 90, 30).rgba == turnedY.rgba);
}

// 0.2.1: superfície da rede (plexus) — faces transparentes entre trios de
// partículas ligadas. Ligada, desenha mais (as faces cobrem área entre as
// linhas), é determinística e desligada volta ao quadro só com linhas.
AUREA_TEST(Gpu, ParticularPlexusSurfaceFillsBetweenConnectedPoints) {
    AUREA_REQUIRE_GPU();
    auto shot = [](bool surface, f32 opacity) {
        Scene3DRig rig(320, 180);
        auto id = rig.e.add_particles(particular::kPresetBase + 8);   // rede
        AUREA_CHECK(id.ok());
        if (!id.ok()) return Image8{};
        Layer* l = current_comp(rig.e)->layer(LayerId::unpack(*id));
        if (l->effects.empty() || l->effects[0].params.size() <= particular::kPlexusSurfacePoints) {
            AUREA_CHECK(false);
            return Image8{};
        }
        EffectInstance& fx = l->effects[0];
        fx.params[particular::kPlexusSurface].constant = ParamValue::boolean(surface);
        fx.params[particular::kPlexusSurfaceOpacity].constant = ParamValue::scalar(opacity);
        // Cena que não satura: mistura normal, linhas fracas, poucos pontos.
        fx.params[particular::kAddMode].constant = ParamValue::boolean(false);
        fx.params[particular::kPlexusOpacity].constant = ParamValue::scalar(40.0f);
        fx.params[particular::kPlexusPoints].constant = ParamValue::scalar(40.0f);
        fx.params[particular::kPlexusSurfacePoints].constant = ParamValue::scalar(40.0f);
        fx.params[particular::kPlexusDistance].constant = ParamValue::scalar(160.0f);
        fx.params[particular::kSize].constant = ParamValue::scalar(4.0f);
        fx.params[particular::kColor].constant = ParamValue::color(0.2f, 0.8f, 1.0f, 1.0f);
        fx.params[particular::kColorEnd].constant = ParamValue::color(0.2f, 0.8f, 1.0f, 1.0f);
        seek_frame(rig.e, 30);
        return rig.capture(320);
    };
    const Image8 lines = shot(false, 30.0f);
    const Image8 faces = shot(true, 30.0f);
    auto light = [](const Image8& img) {
        f64 sum = 0;
        for (usize i = 0; i + 2 < img.rgba.size(); i += 4) sum += img.rgba[i] + img.rgba[i + 1] + img.rgba[i + 2];
        return static_cast<f32>(sum / std::max<f64>(1.0, img.rgba.size() / 4 * 765.0));
    };
    // Pixels que as faces mudaram (fração do quadro).
    u32 changed = 0;
    for (usize i = 0; i + 2 < lines.rgba.size() && i + 2 < faces.rgba.size(); i += 4) {
        const int d = std::abs(lines.rgba[i] - faces.rgba[i]) + std::abs(lines.rgba[i + 1] - faces.rgba[i + 1])
                    + std::abs(lines.rgba[i + 2] - faces.rgba[i + 2]);
        changed += d > 6 ? 1u : 0u;
    }
    const f32 c0 = light(lines), c1 = light(faces);
    const f32 area = static_cast<f32>(changed) / static_cast<f32>(std::max<usize>(1, lines.rgba.size() / 4));
    std::printf("    plexus superficie: brilho so linhas %.4f, com faces %.4f, area mudada %.4f\n", c0, c1, area);
    AUREA_CHECK(c0 > 0.0005f && c0 < 0.9f);              // a cena de referência não está estourada
    AUREA_CHECK(c1 < 0.95f);                             // as faces não estouram para branco
    AUREA_CHECK(area > 0.01f);                           // as faces cobrem área entre as linhas
    AUREA_CHECK(shot(true, 30.0f).rgba == faces.rgba);   // determinístico
    AUREA_CHECK(shot(true, 0.0f).rgba == lines.rgba);    // opacidade 0 = sem faces
    if (const char* dir = std::getenv("AUREA_FX_DUMP"); dir && *dir) {
        (void)write_png(std::string(dir) + "/plexus_linhas.png", lines);
        (void)write_png(std::string(dir) + "/plexus_superficie.png", faces);
    }
}

// Particular com desfoque de movimento por partícula (o do app antigo): cada
// faísca vira um rastro na direção do movimento, do tamanho do trajeto no
// obturador, mais fraco na mesma proporção. Fechado como o resto: o mesmo
// quadro de novo. A chave de desfoque da camada liga o mesmo rastro com o
// obturador da composição.
AUREA_TEST(Gpu, ParticularPerParticleMotionBlurStreaks) {
    AUREA_REQUIRE_GPU();
    enum class Mode { Off, Effect, LayerSwitch, LayerShifted };
    auto shot = [](Mode mode, u32 blurMode = particular::kBlurStretch) {
        Scene3DRig rig(320, 180);
        auto id = rig.e.add_particles(particular::kPresetBase + 4);   // faíscas
        AUREA_CHECK(id.ok());
        if (!id.ok()) return Image8{};
        Composition* comp = current_comp(rig.e);
        Layer* l = comp->layer(LayerId::unpack(*id));
        AUREA_CHECK(!l->effects.empty());
        if (l->effects.empty() || l->effects[0].params.size() <= particular::kShutterAngle) return Image8{};
        EffectInstance& fx = l->effects[0];
        fx.params[particular::kStretch].constant = ParamValue::scalar(0.0f);   // só o rastro do obturador
        // 1.2.0: o rastro esticado é o modo Esticar (o de projetos antigos).
        fx.params[particular::kBlurMode].constant = ParamValue::scalar(static_cast<f32>(blurMode));
        if (mode == Mode::Effect) {
            fx.params[particular::kMotionBlur].constant = ParamValue::boolean(true);
            fx.params[particular::kShutterAngle].constant = ParamValue::scalar(360.0f);
        } else if (mode == Mode::LayerSwitch || mode == Mode::LayerShifted) {
            l->motionBlur = true;
            comp->motion_blur().enabled = true;
            comp->motion_blur().shutterAngle = 360.0f;
            comp->motion_blur().shutterPhase = mode == Mode::LayerSwitch ? -180.f : -90.f;
        }
        seek_frame(rig.e, 30);
        return rig.capture(320);
    };
    const Image8 off = shot(Mode::Off);
    const Image8 fx = shot(Mode::Effect);
    const Image8 sw = shot(Mode::LayerSwitch);
    const f32 c0 = coverage(off), c1 = coverage(fx), c2 = coverage(sw);
    std::printf("    particular desfoque: cobertura sem %.4f, efeito %.4f, chave da camada %.4f\n", c0, c1, c2);
    AUREA_CHECK(c0 > 0.0005f);
    AUREA_CHECK(c1 > c0 * 1.3f);          // os pontos viraram rastros
    AUREA_CHECK(fx.rgba == sw.rgba);      // mesmo obturador, mesmo quadro
    const Image8 shifted = shot(Mode::LayerShifted);
    AUREA_CHECK(shifted.rgba != sw.rgba); // independent phase shifts the exposure
    AUREA_CHECK(shot(Mode::LayerShifted).rgba == shifted.rgba);
    AUREA_CHECK(shot(Mode::Effect).rgba == fx.rgba);   // determinístico
    // Subquadros: o mesmo contrato de obturador (efeito = chave da camada com a
    // mesma janela; a fase desloca), sem a elipse.
    const Image8 subFx = shot(Mode::Effect, particular::kBlurSubframes);
    const Image8 subSw = shot(Mode::LayerSwitch, particular::kBlurSubframes);
    std::printf("    particular subquadros: cobertura efeito %.4f, chave %.4f\n", coverage(subFx), coverage(subSw));
    AUREA_CHECK(coverage(subFx) > c0 * 1.3f);
    AUREA_CHECK(subFx.rgba != fx.rgba);
    AUREA_CHECK(subFx.rgba == subSw.rgba);
    AUREA_CHECK(shot(Mode::LayerShifted, particular::kBlurSubframes).rgba != subSw.rgba);
    if (const char* dir = std::getenv("AUREA_FX_DUMP"); dir && *dir) {
        (void)write_png(std::string(dir) + "/particular_mb_off.png", off);
        (void)write_png(std::string(dir) + "/particular_mb_on.png", fx);
        (void)write_png(std::string(dir) + "/particular_mb_subquadros.png", subFx);
    }
}

// 1.2.0 (F1): o desfoque de movimento das Partículas 3D em Subquadros é o das
// formas — N cópias da partícula ao longo do trajeto, uma por instante do
// obturador, cada uma com peso 1/N — e não mais um quadrado esticado.
namespace {
/// Uma partícula só (rajada de 1, sem sorteio de velocidade, tamanho ou
/// direção) voando para +x a `velocity` px/s, saindo de x = 32, y = 90.
EffectInstance& particular_single(Scene& sc, f32 velocity, f32 size, bool additive, LayerId* out = nullptr) {
    const LayerId id = sc.comp->add_layer(LayerKind::ParticleSystem, "particulas 3d");
    sc.comp->layer(id)->particles.emitterType = static_cast<u32>(ParticleEmitter::Particular);
    if (out) *out = id;
    EffectInstance& fx = sc.add_effect(id, effect_keys::kParticular);
    auto set = [&](u32 p, f32 v) { fx.params[p].constant = ParamValue::scalar(v); };
    for (u32 p : {particular::kVelocityRandom, particular::kGravity, particular::kWindX, particular::kWindY,
                  particular::kWindZ, particular::kAirDrag, particular::kTurbulence, particular::kEmitterW,
                  particular::kEmitterH, particular::kEmitterD, particular::kFadeIn, particular::kFadeOut,
                  particular::kSizeRandom, particular::kStretch, particular::kLifeRandom, particular::kSpread,
                  particular::kColorRandom, particular::kPreRoll, particular::kFeather})
        set(p, 0.0f);
    set(particular::kBehavior, 2.0f);           // rajada
    set(particular::kRate, 1.0f);               // uma partícula
    set(particular::kLife, 10000.0f);
    set(particular::kDirectionTilt, 90.0f);     // mira (1, 0, 0)
    set(particular::kDirectionSpin, 90.0f);
    set(particular::kVelocity, velocity);
    set(particular::kSize, size);
    set(particular::kSizeEnd, 100.0f);
    set(particular::kPositionX, -40.0f);        // x = 160 - 128 = 32
    fx.params[particular::kAddMode].constant = ParamValue::boolean(additive);
    fx.params[particular::kColor].constant = ParamValue::color(1, 1, 1, 1);
    fx.params[particular::kColorEnd].constant = ParamValue::color(1, 1, 1, 1);
    return fx;
}

/// Trechos acesos (vermelho > limiar) da linha `y`: centro de cada um.
std::vector<f32> lit_runs(const FloatImage& img, u32 y, f32 threshold = 0.03f) {
    std::vector<f32> centers;
    f64 sum = 0, weight = 0;
    for (u32 x = 0; x <= img.width; ++x) {
        const f32 v = x < img.width ? img.at(x, y)[0] : 0.0f;
        if (v > threshold) { sum += (x + 0.5) * v; weight += v; continue; }
        if (weight > 0) centers.push_back(static_cast<f32>(sum / weight));
        sum = weight = 0;
    }
    return centers;
}

f32 particular_diff(const FloatImage& a, const FloatImage& b) {
    f32 d = a.px.size() == b.px.size() ? 0.0f : 1e9f;
    for (usize i = 0; i < a.px.size() && i < b.px.size(); ++i) d = std::max(d, std::fabs(a.px[i] - b.px[i]));
    return d;
}
} // namespace

// Subquadros = a média de N quadros sem desfoque com o relógio deslocado aos
// instantes do obturador (aqui deslocado pela pré-rolagem, que só soma tempo).
// Vale na mistura aditiva (um passe só, peso 1/N) e na normal (cada instante
// composto à parte), na prévia em qualidade cheia e no export.
AUREA_TEST(Gpu, ParticularSubframesEqualAverageOfShiftedFrames) {
    AUREA_REQUIRE_GPU();
    constexpr u32 kSamples = 8;
    constexpr f64 kFps = 30.0;
    for (bool additive : {true, false}) {
        auto render = [&](bool blur, f32 preRollMs, bool finalQuality) {
            Scene sc(320, 180, kFps);
            MotionBlurSettings& mb = sc.comp->motion_blur();
            mb.samples = kSamples; mb.previewSamples = kSamples; mb.adaptiveLimit = kSamples;
            EffectInstance& fx = particular_single(sc, 600.0f, 12.0f, additive);
            fx.params[particular::kFeather].constant = ParamValue::scalar(60.0f);
            fx.params[particular::kPreRoll].constant = ParamValue::scalar(preRollMs);
            fx.params[particular::kMotionBlur].constant = ParamValue::boolean(blur);
            fx.params[particular::kShutterAngle].constant = ParamValue::scalar(180.0f);
            return sc.render(FrameIndex{6}, 1, finalQuality);
        };
        // Pré-rolagem de base 100 ms: os instantes antes do quadro cabem nela.
        constexpr f32 kBase = 100.0f;
        const FloatImage blurred = render(true, kBase, true);
        // Obturador do efeito: 180° centrado no quadro, 8 instantes.
        FloatImage average = render(false, kBase, true);
        std::fill(average.px.begin(), average.px.end(), 0.0f);
        for (u32 i = 0; i < kSamples; ++i) {
            const f64 offset = -0.25 + (i + 0.5) * 0.5 / kSamples;
            const FloatImage shot = render(false, kBase + static_cast<f32>(offset / kFps * 1000.0), true);
            for (usize k = 0; k < average.px.size() && k < shot.px.size(); ++k) average.px[k] += shot.px[k] / kSamples;
        }
        const FloatImage sharp = render(false, kBase, true);
        const FloatImage preview = render(true, kBase, false);
        const auto runsSharp = lit_runs(sharp, 90, 0.02f);
        const f32 dAverage = particular_diff(blurred, average), dSharp = particular_diff(blurred, sharp);
        const f32 dPreview = particular_diff(blurred, preview);
        std::printf("    particular subquadros (%s): |borrao - media| %.4f, |borrao - sem| %.4f, |previa - export| %.4f\n",
                    additive ? "aditiva" : "normal", dAverage, dSharp, dPreview);
        AUREA_CHECK(!runsSharp.empty());
        AUREA_CHECK(dSharp > 0.1f);         // o desfoque mudou o quadro
        AUREA_CHECK(dAverage < 0.01f);      // e é a média dos instantes
        AUREA_CHECK(dPreview < 0.002f);     // prévia em qualidade cheia = export
        AUREA_CHECK(particular_diff(render(true, kBase, true), blurred) == 0.0f);   // determinístico
    }
}

// O aceite do F1: a mesma cena com uma forma e uma partícula, com os mesmos
// parâmetros de desfoque (composição: amostras, ângulo e fase), dá o MESMO
// borrão — N cópias nos mesmos lugares do trajeto. O modo Esticar (o de antes)
// continua dando um rastro contínuo só.
AUREA_TEST(Gpu, ParticularSubframesBlurMatchesShapeBlur) {
    AUREA_REQUIRE_GPU();
    constexpr u32 kSamples = 8;
    auto setup = [&](Scene& sc) {
        MotionBlurSettings& mb = sc.comp->motion_blur();
        mb.enabled = true; mb.shutterAngle = 180.0f; mb.shutterPhase = -90.0f;
        mb.samples = kSamples; mb.previewSamples = kSamples; mb.adaptiveLimit = kSamples;
    };
    // Forma 4×4 indo de x = 32 (quadro 0) a x = 232 (quadro 2): 100 px/quadro.
    Scene shapeScene(320, 180);
    setup(shapeScene);
    const LayerId shapeId = shapeScene.solid(4, 4, {1, 1, 1, 1}, 32, 90);
    Layer* shape = shapeScene.comp->layer(shapeId);
    shape->motionBlur = true;
    auto& track = shape->tracks.get_or_create(TrackProperty::PositionX);
    track.set(FrameIndex{0}, 32.0f, Interpolation::Linear);
    track.set(FrameIndex{2}, 232.0f, Interpolation::Linear);
    const FloatImage shapeBlur = shapeScene.render(FrameIndex{1}, 1, true);
    // Partícula de 4 px a 3000 px/s = 100 px/quadro, saindo de x = 32 no quadro 0.
    auto particle = [&](u32 mode) {
        Scene sc(320, 180);
        setup(sc);
        LayerId id;
        EffectInstance& fx = particular_single(sc, 3000.0f, 4.0f, true, &id);
        fx.params[particular::kBlurMode].constant = ParamValue::scalar(static_cast<f32>(mode));
        sc.comp->layer(id)->motionBlur = true;
        return sc.render(FrameIndex{1}, 1, true);
    };
    const FloatImage particleBlur = particle(particular::kBlurSubframes);
    const FloatImage stretched = particle(particular::kBlurStretch);
    const auto shapeRuns = lit_runs(shapeBlur, 90), particleRuns = lit_runs(particleBlur, 90);
    const auto stretchRuns = lit_runs(stretched, 90);
    std::printf("    forma x particula: copias %zu x %zu (esticar: %zu)\n", shapeRuns.size(), particleRuns.size(),
                stretchRuns.size());
    for (usize i = 0; i < shapeRuns.size() && i < particleRuns.size(); ++i)
        std::printf("      copia %zu: forma x=%.2f particula x=%.2f\n", i, shapeRuns[i], particleRuns[i]);
    AUREA_CHECK_EQ(shapeRuns.size(), static_cast<usize>(kSamples));
    AUREA_CHECK_EQ(particleRuns.size(), shapeRuns.size());
    for (usize i = 0; i < shapeRuns.size() && i < particleRuns.size(); ++i)
        AUREA_CHECK(std::fabs(shapeRuns[i] - particleRuns[i]) < 0.75f);
    AUREA_CHECK_EQ(stretchRuns.size(), static_cast<usize>(1));   // Esticar: um rastro contínuo
}

// Projeto antigo: a instância sem o slot novo (salva antes de 1.2.0) fica em
// Esticar — o mesmo quadro de antes —; o efeito novo nasce em Subquadros.
// Salvar e reabrir completa o slot com 0 e não muda nada.
AUREA_TEST(Gpu, ParticularLegacyInstanceKeepsStretchBlur) {
    AUREA_REQUIRE_GPU();
    auto render = [&](int mode) {   // -1 = sem o slot (projeto antigo)
        Scene sc(320, 180);
        EffectInstance& fx = particular_single(sc, 900.0f, 10.0f, true);
        fx.params[particular::kMotionBlur].constant = ParamValue::boolean(true);
        fx.params[particular::kShutterAngle].constant = ParamValue::scalar(270.0f);
        AUREA_CHECK_EQ(fx.params[particular::kBlurMode].constant.as_enum(), static_cast<u32>(particular::kBlurSubframes));
        if (mode < 0) fx.params.resize(particular::kBlurMode);
        else fx.params[particular::kBlurMode].constant = ParamValue::scalar(static_cast<f32>(mode));
        return sc.render(FrameIndex{4}, 1, true);
    };
    const FloatImage legacy = render(-1), stretch = render(particular::kBlurStretch);
    const FloatImage subframes = render(particular::kBlurSubframes);
    std::printf("    particular antigo: |sem slot - esticar| %.4f, |sem slot - subquadros| %.4f\n",
                particular_diff(legacy, stretch), particular_diff(legacy, subframes));
    AUREA_CHECK(particular_diff(legacy, stretch) == 0.0f);
    AUREA_CHECK(particular_diff(legacy, subframes) > 0.05f);

    // Salvar/reabrir pelo motor: o slot que falta volta como 0 (Esticar).
    Scene3DRig rig(320, 180);
    auto id = rig.e.add_particles(particular::kPresetBase + 4);   // faíscas
    AUREA_CHECK(id.ok());
    if (!id.ok()) return;
    auto effect = [&]() -> EffectInstance& { return current_comp(rig.e)->layer(LayerId::unpack(*id))->effects[0]; };
    AUREA_CHECK_EQ(effect().params[particular::kBlurMode].constant.as_enum(), static_cast<u32>(particular::kBlurSubframes));
    effect().params[particular::kMotionBlur].constant = ParamValue::boolean(true);
    effect().params[particular::kShutterAngle].constant = ParamValue::scalar(360.0f);
    effect().params.resize(particular::kBlurMode);
    seek_frame(rig.e, 30);
    const Image8 before = rig.capture(320);
    effect().params.push_back(ParamSlot{});
    effect().params[particular::kBlurMode].constant = ParamValue::scalar(0.0f);
    AUREA_CHECK(rig.capture(320).rgba == before.rgba);   // sem o slot = Esticar
    effect().params.resize(particular::kBlurMode);
    const std::string path = (std::filesystem::temp_directory_path() / "aurea-particular-legado.aurea").string();
    AUREA_CHECK(rig.e.save_project(path.c_str()).ok());
    AUREA_CHECK(rig.e.load_project(path.c_str()).ok());
    Layer* reopened = current_comp(rig.e)->layer(LayerId::unpack(*id));
    AUREA_CHECK(reopened && !reopened->effects.empty());
    if (!reopened || reopened->effects.empty()) return;
    AUREA_CHECK_EQ(reopened->effects[0].params.size(), static_cast<usize>(particular::kParamCount));
    if (reopened->effects[0].params.size() > particular::kBlurMode)
        AUREA_CHECK_EQ(reopened->effects[0].params[particular::kBlurMode].constant.as_enum(), 0u);
    seek_frame(rig.e, 30);
    AUREA_CHECK(rig.capture(320).rgba == before.rgba);
    std::remove(path.c_str());
    std::remove((path + ".bak").c_str());
}

#if defined(AUREA_TEST_VULKAN)
AUREA_TEST(Gpu, RotobrushCaptureWaitsForColdInferenceAfterReload) {
    AUREA_REQUIRE_GPU();
    Scene3DRig rig(256, 256, true);
    auto pixels = uniform_image(256, 256, 30, 120, 70);
    for (u32 y = 0; y < 256; ++y) for (u32 x = 0; x < 256; ++x)
        if ((int(x) - 128) * (int(x) - 128) + (int(y) - 128) * (int(y) - 128) < 64 * 64) {
            auto* pixel = &pixels.rgba[(y * 256 + x) * 4];
            pixel[0] = 220; pixel[1] = 40; pixel[2] = 30;
        }
    std::filesystem::create_directories("build/reference");
    const std::string source = std::filesystem::absolute("build/reference/roto-capture-source.png").string();
    const std::string path = std::filesystem::absolute("build/reference/roto-capture-reload.aurea").string();
    Image8 sourceImage; sourceImage.width = 256; sourceImage.height = 256; sourceImage.rgba = pixels.rgba;
    AUREA_CHECK(write_png(source, sourceImage));
    const auto id = rig.e.import_image(pixels.rgba.data(), 256, 256, "circle", source.c_str());
    AUREA_CHECK(id.ok()); if (!id.ok()) return;
    auto* comp = rig.e.project()->timeline().composition(rig.e.project()->timeline().current());
    comp->set_background(Color{0, 0, 0, 1});
    comp->set_transparent_background(false);
    auto* layer = comp->layer(LayerId::unpack(*id));
    EffectInstance effect;
    effect.id = layer->alloc_effect_id(); effect.type = effect_type_id(effect_keys::kRotobrush);
    initialize_instance(effect, *rig.e.effects().params(effect.type));
    layer->effects.push_back(std::move(effect));
    // No preview warmup: the first capture must wait for inference itself.
    const auto before = rig.capture(256);
    AUREA_CHECK_EQ(before.rgba.size(), 256u * 256u * 4u);
    if (before.rgba.size() != 256u * 256u * 4u) return;
    AUREA_CHECK(before.at(128, 128)[0] > 180);
    AUREA_CHECK(before.at(0, 0)[1] < 15);
    AUREA_CHECK(rig.e.save_project(path.c_str()).ok());
    AUREA_CHECK(rig.e.load_project(path.c_str()).ok());
    auto* foreground = rig.e.renderer().foreground_service();
    AUREA_CHECK(foreground != nullptr); if (!foreground) return;
    auto inferenceLock = ai::DepthMapGpuTestAccess::block_inference(*foreground);
    Image8 reopened; Status captured;
    std::thread capture([&] { captured = rig.e.capture_frame_rgba(256, reopened.rgba, reopened.width, reopened.height); });
    for (u32 attempt = 0; attempt < 200 && foreground->activity_state() != 1; ++attempt)
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    AUREA_CHECK_EQ(foreground->activity_state(), 1u);
    std::atomic<bool> detached{false};
    std::thread detach([&] { rig.e.detach_surface(); detached.store(true, std::memory_order_release); });
    for (u32 attempt = 0; attempt < 100 && !detached.load(std::memory_order_acquire); ++attempt)
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    const bool detachedWhileInferenceBlocked = detached.load(std::memory_order_acquire);
    inferenceLock.unlock();
    capture.join(); detach.join();
    AUREA_CHECK_MSG(detachedWhileInferenceBlocked, "surface detach must not wait for local AI inference");
    AUREA_CHECK(captured.ok());
    AUREA_CHECK_EQ(reopened.rgba.size(), before.rgba.size());
    if (reopened.rgba.size() == before.rgba.size()) {
        std::printf("    cold/reopened corner G: %u/%u, center R: %u/%u\n",
                    before.at(0, 0)[1], reopened.at(0, 0)[1], before.at(128, 128)[0], reopened.at(128, 128)[0]);
        AUREA_CHECK(reopened.at(128, 128)[0] > 180);
        AUREA_CHECK(reopened.at(0, 0)[1] < 15);
        AUREA_CHECK(reopened.rgba == before.rgba);
    }
    std::remove(source.c_str()); std::remove(path.c_str()); std::remove((path + ".bak").c_str());
}

AUREA_TEST(Gpu, RotobrushBundledModelWorksWithoutDirectoryOrDownload) {
    AUREA_REQUIRE_GPU();
    Scene s(320, 320); s.comp->set_transparent_background(true);
    auto pixels = uniform_image(320, 320, 30, 120, 70);
    for (u32 y = 0; y < 320; ++y) for (u32 x = 0; x < 320; ++x)
        if ((int(x) - 160) * (int(x) - 160) + (int(y) - 160) * (int(y) - 160) < 6400) {
            auto* p = &pixels.rgba[(y * 320 + x) * 4]; p[0] = 220; p[1] = 40; p[2] = 30;
        }
    const auto id = s.image(std::move(pixels), 160, 160);
    s.add_effect(id, effect_keys::kRotobrush);
    auto& renderer = gpu().renderer;
    renderer.set_foreground_model_directory("");
    RenderSettings settings; settings.finalQuality = true;
    FrameSnapshot snapshot;
    auto prepare = [&] {
        renderer.prepare(*s.comp, s.project, FrameIndex{0}, &s.media, &Scene::lookup, &s,
            settings, 1, 0, DecodeMode::Still, 1.f, snapshot);
    };
    prepare();
    AUREA_CHECK(renderer.foreground_service() != nullptr);
    AUREA_CHECK(!renderer.take_incomplete());
    const auto offline = s.render(FrameIndex{0}, 1, true);
    AUREA_CHECK(offline.v(160, 160).w > .9f);
    AUREA_CHECK(offline.v(0, 0).w < .01f);
    renderer.set_foreground_model_directory("engine/tests/fixtures/no-such-rotobrush-model");
    prepare();
    AUREA_CHECK(renderer.foreground_service() != nullptr);
    AUREA_CHECK(!renderer.take_incomplete());
    renderer.set_foreground_model_directory("engine/assets/rotobrush");
    AUREA_CHECK(renderer.foreground_service() == nullptr);
    const auto mask = s.render(FrameIndex{0}, 1, true);
    AUREA_CHECK(mask.v(160, 160).w > .9f);
    AUREA_CHECK(mask.v(0, 0).w < .01f);
    auto* ready = renderer.foreground_service();
    renderer.set_foreground_model_directory("engine/assets/rotobrush");
    AUREA_CHECK(renderer.foreground_service() == ready);
}

AUREA_TEST(Gpu, NewToolsRotobrushRealMaskAndControls) {
    AUREA_REQUIRE_GPU();
    Scene s(320,320); s.comp->set_transparent_background(true);
    auto px=uniform_image(320,320,30,120,70);
    for(u32 y=0;y<320;++y)for(u32 x=0;x<320;++x)if((int(x)-160)*(int(x)-160)+(int(y)-160)*(int(y)-160)<6400) {
        auto* p=&px.rgba[(y*320+x)*4];p[0]=220;p[1]=40;p[2]=30;
    }
    const auto id=s.image(std::move(px),160,160);
    gpu().renderer.set_foreground_model_directory("engine/assets/rotobrush");
    auto& fx=s.add_effect(id,"aurea.key.rotobrush");
    const auto mask=s.render(FrameIndex{0},1,true);
    AUREA_CHECK(mask.v(160,160).w>.9f); AUREA_CHECK(mask.v(0,0).w<.01f);
    fx.params[3].constant=ParamValue::boolean(true);
    const auto inverted=s.render(FrameIndex{0},1,true);
    AUREA_CHECK(inverted.v(160,160).w<.01f);AUREA_CHECK(inverted.v(0,0).w>.9f);
    fx.params[4].constant=ParamValue::scalar(0);
    const auto original=s.render(FrameIndex{0},1,true);
    AUREA_CHECK(original.v(0,0).w>.9f);
    (void)write_png("build/new-tools-roto-original.png",original.encoded());
    (void)write_png("build/new-tools-roto-cutout.png",mask.encoded());
}
AUREA_TEST(Gpu, Regression2131RotobrushVideoDoesNotFlashOriginalWhileMaskIsPending) {
    AUREA_REQUIRE_GPU();
    SyntheticConfig cfg;cfg.width=128;cfg.height=96;cfg.pattern=SyntheticPattern::MovingSquare;
    Scene s(128,96);s.comp->set_transparent_background(true);
    const auto id=s.video(cfg,64,48);
    s.project.asset(s.comp->layer(id)->source)->video.frameCount=FrameIndex{cfg.frameCount};
    gpu().renderer.set_foreground_model_directory("engine/assets/rotobrush");
    s.add_effect(id,"aurea.key.rotobrush");
    (void)s.render(FrameIndex{0},1,false);
    auto* svc=gpu().renderer.foreground_service();AUREA_CHECK(svc);if(!svc)return;
    // Finish one exact source frame. Playback then advances faster than inference.
    const auto ready=s.render(FrameIndex{5},1,true);
    const auto pending=s.render(FrameIndex{6},1,false);
    AUREA_CHECK(gpu().renderer.take_incomplete());
    f32 sum=0;for(u32 y=0;y<96;++y)for(u32 x=0;x<128;++x)sum+=pending.v(x,y).w;
    AUREA_CHECK(sum<128*96*.8f); // the original was fully opaque on every pending frame
    // Same-frame redraw/export and reverse seek must agree, even with a cold cache.
    const auto next=s.render(FrameIndex{6},1,true);
    const auto preview=s.render(FrameIndex{6},1,false);
    AUREA_CHECK(depth_max_diff(next,preview)<.002f);
    (void)s.render(FrameIndex{80},1,true);
    svc->clear();
    // Drop GPU map cache too: no previous preview history can conceal a difference.
    gpu().renderer.release_project_resources();
    const auto reversed=s.render(FrameIndex{5},1,true);
    AUREA_CHECK(depth_max_diff(ready,reversed)<.002f);
    gpu().renderer.release_project_resources();
}

AUREA_TEST(Gpu, Regression2131RotobrushCoversPortraitSourceAtReducedPreviewSize) {
    AUREA_REQUIRE_GPU();Scene s(240,480);s.comp->set_transparent_background(true);
    auto px=uniform_image(240,480,30,120,70);
    for(u32 y=0;y<480;++y)for(u32 x=0;x<240;++x)
        if((int(x)-80)*(int(x)-80)*4+(int(y)-310)*(int(y)-310)<10000) {
            auto* p=&px.rgba[(y*240+x)*4];p[0]=220;p[1]=40;p[2]=30;
        }
    const auto id=s.image(std::move(px),120,240);
    gpu().renderer.set_foreground_model_directory("engine/assets/rotobrush");
    s.add_effect(id,"aurea.key.rotobrush");
    const auto full=s.render(FrameIndex{0},1,true),half=s.render(FrameIndex{0},2,false);
    for(u32 y: {250u,280u,310u,340u,370u}) {
        AUREA_CHECK(full.v(80,y).w>.9f);
        AUREA_CHECK(half.v(40,y/2).w>.9f);
    }
    AUREA_CHECK(full.v(200,60).w<.01f);AUREA_CHECK(half.v(100,30).w<.01f);
    gpu().renderer.release_project_resources();
}

// Roto Brush: traço de fundo pintado sobre o que a rede chama de objeto tira
// o objeto no EXPORT (a captura fria espera o recorte), sobrevive a salvar e
// reabrir, e desfazer o traço devolve o recorte da rede.
AUREA_TEST(Gpu, RotoBrushStrokeCutsCaptureAndSurvivesReload) {
    AUREA_REQUIRE_GPU();
    Scene3DRig rig(256, 256, true);
    auto pixels = uniform_image(256, 256, 30, 120, 70);
    for (u32 y = 0; y < 256; ++y) for (u32 x = 0; x < 256; ++x)
        if ((int(x) - 128) * (int(x) - 128) + (int(y) - 128) * (int(y) - 128) < 64 * 64) {
            auto* pixel = &pixels.rgba[(y * 256 + x) * 4];
            pixel[0] = 220; pixel[1] = 40; pixel[2] = 30;
        }
    std::filesystem::create_directories("build/reference");
    const std::string source = std::filesystem::absolute("build/reference/roto-brush-source.png").string();
    const std::string path = std::filesystem::absolute("build/reference/roto-brush-reload.aurea").string();
    Image8 sourceImage; sourceImage.width = 256; sourceImage.height = 256; sourceImage.rgba = pixels.rgba;
    AUREA_CHECK(write_png(source, sourceImage));
    const auto id = rig.e.import_image(pixels.rgba.data(), 256, 256, "circle", source.c_str());
    AUREA_CHECK(id.ok()); if (!id.ok()) return;
    auto* comp = rig.e.project()->timeline().composition(rig.e.project()->timeline().current());
    comp->set_background(Color{0, 0, 0, 1});
    comp->set_transparent_background(false);
    auto* layer = comp->layer(LayerId::unpack(*id));
    EffectInstance effect;
    effect.id = layer->alloc_effect_id(); effect.type = effect_type_id(effect_keys::kRotobrush);
    initialize_instance(effect, *rig.e.effects().params(effect.type));
    const u32 effectId = effect.id;
    layer->effects.push_back(std::move(effect));
    const auto plain = rig.capture(256);
    AUREA_CHECK(plain.rgba.size() == 256u * 256u * 4u); if (plain.rgba.size() != 256u * 256u * 4u) return;
    AUREA_CHECK(plain.at(128, 128)[0] > 180);       // a rede: o disco é objeto
    // Traço de FUNDO cruzando o disco (px da composição).
    const f32 xy[] = {100.f, 110.f, 128.f, 128.f, 150.f, 140.f};
    AUREA_CHECK(rig.e.roto_add_stroke(*id, effectId, true, 6.f, xy, 3));
    u32 info[3]{};
    AUREA_CHECK(rig.e.roto_stroke_info(*id, effectId, info));
    AUREA_CHECK_EQ(info[0], 1u); AUREA_CHECK_EQ(info[1], 1u); AUREA_CHECK_EQ(info[2], 1u);
    const auto cut = rig.capture(256);
    AUREA_CHECK(cut.rgba.size() == plain.rgba.size()); if (cut.rgba.size() != plain.rgba.size()) return;
    std::printf("    disco: rede R=%u, com traco de fundo R=%u (borda %u)\n", plain.at(128, 128)[0], cut.at(128, 128)[0], cut.at(180, 128)[0]);
    AUREA_CHECK(cut.at(128, 128)[0] < 40);          // o pintado saiu
    AUREA_CHECK(cut.at(180, 128)[0] < 40);          // e a região da mesma cor, longe do traço
    AUREA_CHECK(rig.e.save_project(path.c_str()).ok());
    AUREA_CHECK(rig.e.load_project(path.c_str()).ok());
    u32 reopened[3]{};
    AUREA_CHECK(rig.e.roto_stroke_info(*id, effectId, reopened));
    AUREA_CHECK_EQ(reopened[1], 1u);
    const auto again = rig.capture(256);
    AUREA_CHECK(again.rgba == cut.rgba);            // cache frio, mesmo recorte
    AUREA_CHECK(rig.e.roto_undo_stroke(*id, effectId));
    const auto undone = rig.capture(256);
    AUREA_CHECK(undone.rgba.size() == plain.rgba.size());
    if (undone.rgba.size() == plain.rgba.size()) AUREA_CHECK(undone.at(128, 128)[0] > 180);
    std::remove(source.c_str()); std::remove(path.c_str()); std::remove((path + ".bak").c_str());
}

AUREA_TEST(Gpu, RotoBrushRefineEdgeFollowsTheSourceEdgeInTheRender) {
    // O caminho inteiro (rede + traço + refino + textura R8/RGBA8 + shader):
    // numa foto 1280×720 o recorte refinado acompanha a borda do disco melhor
    // que a grade 320² (raio 0 = o desenho de antes).
    AUREA_REQUIRE_GPU();
    const u32 W = 1280, H = 720;
    Scene3DRig rig(W, H, true);
    auto pixels = uniform_image(W, H, 30, 120, 70);
    std::vector<f32> truth(static_cast<usize>(W) * H, 0.f);
    const f32 cx = 610.f, cy = 380.f, r = 230.f;
    for (u32 y = 0; y < H; ++y) for (u32 x = 0; x < W; ++x) {
        u32 hit = 0;
        for (u32 sy = 0; sy < 4; ++sy) for (u32 sx = 0; sx < 4; ++sx) {
            const f32 dx = x + (sx + .5f) / 4 - cx, dy = y + (sy + .5f) / 4 - cy;
            hit += dx * dx + dy * dy < r * r;
        }
        const f32 a = hit / 16.f;
        truth[static_cast<usize>(y) * W + x] = a;
        auto* p = &pixels.rgba[(static_cast<usize>(y) * W + x) * 4];
        const f32 tex = static_cast<f32>(((x * 73856093u) ^ (y * 19349663u)) % 21) - 10.f;
        const f32 bg[3] = {30.f + tex, 120.f + tex + x / 32.f, 70.f + y / 24.f}, fg[3] = {220.f, 40.f, 30.f};
        for (u32 c = 0; c < 3; ++c) p[c] = static_cast<u8>(std::clamp(a * fg[c] + (1 - a) * bg[c], 0.f, 255.f));
    }
    std::filesystem::create_directories("build/reference");
    const std::string source = std::filesystem::absolute("build/reference/roto-refine-source.png").string();
    Image8 sourceImage; sourceImage.width = W; sourceImage.height = H; sourceImage.rgba = pixels.rgba;
    AUREA_CHECK(write_png(source, sourceImage));
    const auto id = rig.e.import_image(pixels.rgba.data(), W, H, "disc", source.c_str());
    AUREA_CHECK(id.ok()); if (!id.ok()) return;
    auto* comp = rig.e.project()->timeline().composition(rig.e.project()->timeline().current());
    comp->set_background(Color{0, 0, 0, 1});
    comp->set_transparent_background(false);
    auto* layer = comp->layer(LayerId::unpack(*id));
    EffectInstance effect;
    effect.id = layer->alloc_effect_id(); effect.type = effect_type_id(effect_keys::kRotobrush);
    initialize_instance(effect, *rig.e.effects().params(effect.type));
    const u32 effectId = effect.id;
    layer->effects.push_back(std::move(effect));
    const f32 xy[] = {cx - 40.f, cy, cx + 40.f, cy};
    AUREA_CHECK(rig.e.roto_add_stroke(*id, effectId, false, 10.f, xy, 2));
    // Fundo: um anel em volta do disco (como quem corrige um vazamento da
    // rede na textura); o teste mede a BORDA, não a segmentação.
    std::vector<f32> ring;
    for (u32 i = 0; i <= 48; ++i) {
        const f32 t = static_cast<f32>(i) / 48.f * 6.2831853f;
        ring.push_back(std::clamp(cx + (r + 60.f) * std::cos(t), 2.f, W - 3.f));
        ring.push_back(std::clamp(cy + (r + 60.f) * std::sin(t), 2.f, H - 3.f));
    }
    AUREA_CHECK(rig.e.roto_add_stroke(*id, effectId, true, 10.f, ring.data(), static_cast<u32>(ring.size() / 2)));
    auto& fx = comp->layer(LayerId::unpack(*id))->effects.back();
    AUREA_CHECK(fx.params.size() > ai::kRotoEdgeRadiusParam);
    if (fx.params.size() <= ai::kRotoEdgeRadiusParam) return;
    AUREA_CHECK_NEAR(fx.params[ai::kRotoEdgeRadiusParam].constant.v[0], 6.f, 1e-6);   // instância nova: refino ligado
    const auto refined = rig.capture(W);
    fx.params[ai::kRotoEdgeRadiusParam].constant = ParamValue::scalar(0.f);            // a grade, como antes
    const auto grid = rig.capture(W);
    AUREA_CHECK(refined.rgba.size() == static_cast<usize>(W) * H * 4 && grid.rgba.size() == refined.rgba.size());
    if (refined.rgba.size() != grid.rgba.size() || refined.rgba.size() != static_cast<usize>(W) * H * 4) return;
    // Borda: o vermelho de saída esperado = α·I (fundo preto), comparado em linear.
    auto lin = [](f32 v) { v /= 255.f; return v <= .04045f ? v / 12.92f : std::pow((v + .055f) / 1.055f, 2.4f); };
    f64 eRef = 0, eGrid = 0; u64 n = 0;
    for (u32 y = 0; y < H; ++y) for (u32 x = 0; x < W; ++x) {
        const f32 d = std::hypot(x + .5f - cx, y + .5f - cy) - r;
        if (std::fabs(d) > 4.f) continue;
        const usize i = static_cast<usize>(y) * W + x;
        const f32 expected = truth[i] * lin(pixels.rgba[i * 4]);
        eRef += std::fabs(lin(refined.rgba[i * 4]) - expected);
        eGrid += std::fabs(lin(grid.rgba[i * 4]) - expected);
        ++n;
    }
    eRef /= std::max<u64>(1, n); eGrid /= std::max<u64>(1, n);
    std::printf("    disco 1280x720: erro do vermelho na borda (linear) grade %.4f, refinado %.4f (%llu px)\n", eGrid, eRef,
                static_cast<unsigned long long>(n));
    (void)write_png("build/roto-refine-grid.png", grid);
    (void)write_png("build/roto-refine-refined.png", refined);
    AUREA_CHECK(eRef < 0.8 * eGrid);
    AUREA_CHECK(refined.at(static_cast<u32>(cx), static_cast<u32>(cy))[0] > 180);   // o objeto fica
    AUREA_CHECK(refined.at(40, 40)[1] < 20);                                         // o fundo sai
    std::remove(source.c_str());
}

AUREA_TEST(Gpu, LensDistortionEffectMovesPixelsLikeTheSolverModel) {
    // O efeito usa o mesmo modelo do rastreio (tracking::lens_distort): um
    // ponto vai para onde a conta da CPU diz, nas duas direções.
    AUREA_REQUIRE_GPU();
    const u32 W = 640, H = 360;
    for (const u32 direction : {0u, 1u}) {
        Scene3DRig rig(W, H);
        auto pixels = uniform_image(W, H, 0, 0, 0);
        const f32 px = 480.f, py = 100.f;   // perto da borda o bastante para a curva mexer, dentro nas duas direções
        for (int dy = -3; dy <= 3; ++dy) for (int dx = -3; dx <= 3; ++dx) {
            auto* p = &pixels.rgba[(static_cast<usize>(py + dy) * W + static_cast<usize>(px + dx)) * 4];
            p[0] = p[1] = p[2] = 255;
        }
        const auto id = rig.e.import_image(pixels.rgba.data(), W, H, "dot");
        AUREA_CHECK(id.ok()); if (!id.ok()) return;
        auto* comp = rig.e.project()->timeline().composition(rig.e.project()->timeline().current());
        comp->set_background(Color{0, 0, 0, 1});
        comp->set_transparent_background(false);
        auto* layer = comp->layer(LayerId::unpack(*id));
        EffectInstance effect;
        effect.id = layer->alloc_effect_id(); effect.type = effect_type_id(effect_keys::kLensDistortionMatch);
        const auto* specs = rig.e.effects().params(effect.type);
        AUREA_CHECK(specs != nullptr); if (!specs) return;
        initialize_instance(effect, *specs);
        const f32 k1 = -0.12f, k2 = 0.01f;
        effect.params[0].constant = ParamValue::scalar(k1);
        effect.params[1].constant = ParamValue::scalar(k2);
        effect.params[4].constant = ParamValue::scalar(static_cast<f32>(direction));
        layer->effects.push_back(std::move(effect));
        const auto img = rig.capture(W);
        AUREA_CHECK(img.width == W && img.height == H); if (img.width != W || img.height != H) return;
        f64 sx = 0, sy = 0, sw = 0;
        for (u32 y = 0; y < H; ++y) for (u32 x = 0; x < W; ++x) {
            const f32 v = img.at(x, y)[1];
            if (v < 40) continue;
            sx += (x + .5) * v; sy += (y + .5) * v; sw += v;
        }
        AUREA_CHECK(sw > 0); if (sw <= 0) return;
        const f32 h = H * .5f;
        const Vec2 q{(px + .5f - W * .5f) / h, (py + .5f - H * .5f) / h};
        // Remover: a saída tem o ponto sem distorção; aplicar: o distorcido.
        const Vec2 m = direction == 0 ? tracking::lens_undistort(q, k1, k2) : tracking::lens_distort(q, k1, k2);
        const f32 ex = W * .5f + m.x * h, ey = H * .5f + m.y * h;
        std::printf("    lente %s: ponto (%.1f, %.1f) -> render (%.1f, %.1f), conta da CPU (%.1f, %.1f)\n",
                    direction == 0 ? "remover" : "aplicar", px + .5f, py + .5f, sx / sw, sy / sw, ex, ey);
        AUREA_CHECK(std::hypot(sx / sw - ex, sy / sw - ey) < 1.5);
        AUREA_CHECK(std::hypot(ex - (px + .5f), ey - (py + .5f)) > 10.0);   // a distorção mexeu mesmo
    }
}

AUREA_TEST(Gpu, NewToolsGridVisibleAndMorphChangesFrame) {
    AUREA_REQUIRE_GPU(); Scene3DRig rig(320,240);
    std::vector<u64> ids;
    for(u32 i=0;i<6;++i){auto r=rig.e.add_shape(0);AUREA_CHECK(r.ok());if(!r.ok())return;ids.push_back(*r);}
    auto r=rig.e.create_grid(ids.data(),6);AUREA_CHECK(r.ok());if(!r.ok())return;
    auto* comp=current_comp(rig.e);auto* root=comp->layer(LayerId::unpack(*r));auto& fx=root->effects.front();
    fx.params[2].constant=ParamValue::scalar(80);fx.params[3].constant=ParamValue::scalar(80);fx.params[4].constant=ParamValue::scalar(85);
    for(auto id:ids){auto* l=comp->layer(LayerId::unpack(id));l->transform.scale={.5f,.5f,.5f};}
    seek_frame(rig.e,0);const auto rect=rig.capture(320);
    AUREA_CHECK(coverage(rect)>.015f);
    fx.params[11].constant=ParamValue::scalar(100);seek_frame(rig.e,0);const auto radial=rig.capture(320);
    AUREA_CHECK(coverage(radial)>.015f);AUREA_CHECK(radial.rgba!=rect.rgba);
    (void)write_png("build/new-tools-grid-rect.png",rect);(void)write_png("build/new-tools-grid-radial.png",radial);
}
AUREA_TEST(Gpu, NewToolsPsdGroupsAndMasksSurviveRenderingAndReload) {
    AUREA_REQUIRE_GPU(); Scene3DRig rig(8,4,true);
    const std::string fixture = std::string(AUREA_TEST_DATA_DIR) + "/../fixtures/psd/groups-mask-8-2.psd";
    auto r=rig.e.import_psd(fixture.c_str(),"PSD");
    AUREA_CHECK(r.ok());if(!r.ok())return;
    seek_frame(rig.e,0);const auto before=rig.capture(8);
    AUREA_CHECK(before.at(1,1)[0]>90);AUREA_CHECK(before.at(1,1)[1]<8);
    AUREA_CHECK(before.at(2,1)[0]<8); // zero in the embedded layer mask
    AUREA_CHECK(rig.e.save_project("build/new-tools-psd.aurea").ok());
    AUREA_CHECK(rig.e.load_project("build/new-tools-psd.aurea").ok());
    seek_frame(rig.e,0);const auto after=rig.capture(8);
    AUREA_CHECK(before.rgba==after.rgba);
}

AUREA_TEST(Gpu, Regression2128AnimatorEffectChangesPixelsAndReopens) {
    AUREA_REQUIRE_GPU(); Scene3DRig rig(640,360);
    const auto id=rig.e.add_text("AUREA");AUREA_CHECK(id.ok());if(!id.ok())return;
    auto* l=current_comp(rig.e)->layer(LayerId::unpack(*id));
    EffectInstance fx;fx.id=l->alloc_effect_id();fx.type=effect_type_id(text::kAnimatorEffect);
    ParameterRegistry params;text::declare_animator_effect_params(params);initialize_instance(fx,params);l->effects.push_back(fx);text::migrate_text_effects(*l);
    auto capture=[&](i64 f=0){seek_frame(rig.e,f);return rig.capture(640);};
    const auto base=capture();AUREA_CHECK(coverage(base)>.001f);
    l->text.animators[0].props|=kTextPropFill;
    l->text.animators[0].fill=Vec4{1,0,0,1};
    const auto red=capture();AUREA_CHECK(max_diff(base,red)>50);
    l->text.animators[0].blur=12;
    const auto blur=capture();AUREA_CHECK(max_diff(red,blur)>30);
    auto& track=l->tracks.get_or_create(TrackProperty::TextAnimParam,0,text::kPosX);
    track.set(FrameIndex{0},0);track.set(FrameIndex{30},120);for(auto& k:track.keys)k.interp=Interpolation::Linear;
    const auto moved=capture(30);AUREA_CHECK(max_diff(blur,moved)>30);
    AUREA_CHECK(rig.e.save_project("build/regression-2128-animator.aurea").ok());
    AUREA_CHECK(rig.e.load_project("build/regression-2128-animator.aurea").ok());
    AUREA_CHECK(max_diff(moved,capture(30))<=3);
    (void)write_png("build/regression-2128-text-base.png",base);
    (void)write_png("build/regression-2128-text-blur.png",blur);
}

AUREA_TEST(Gpu, Regression2132AnimatorControlsChangePausedFrameViaCommands) {
    AUREA_REQUIRE_GPU();
    for (bool extruded : {false, true}) {
    Scene3DRig rig(640, 360);
    scene3d::Text3DSpec spec; spec.content = "AUREA";
    const auto added = extruded ? rig.e.add_text3d(spec) : rig.e.add_text("AUREA");
    AUREA_CHECK(added.ok()); if (!added.ok()) return;
    const auto id = LayerId::unpack(*added);
    Command add; add.type = CommandType::EffectAdd;
    add.effect_add = {id, effect_type_id(text::kAnimatorEffect), kInvalidIndex};
    AUREA_CHECK(rig.e.apply_command(add).ok());
    auto scalar = [&](u32 param, f32 value) { AUREA_CHECK(rig.e.set_text_anim_param(*added, 0, param, value)); };
    auto vector = [&](u32 first, f32 x, f32 y, f32 z) {
        AUREA_CHECK(rig.e.set_text_anim_param(*added, 0, first, x));
        AUREA_CHECK(rig.e.set_text_anim_param(*added, 0, first + 1, y));
        if (first == text::kPosX) AUREA_CHECK(rig.e.set_text_anim_param(*added, 0, first + 2, z));
    };
    const auto base = rig.capture(640); AUREA_CHECK(coverage(base) > .001f);
    vector(text::kPosX, 100, 30, 0);
    const auto position = rig.capture(640); AUREA_CHECK(max_diff(base, position) > 50);
    vector(text::kPosX, 0, 0, 0);
    vector(text::kScaleX, 50, 50, 0);
    const auto scale = rig.capture(640); AUREA_CHECK(max_diff(base, scale) > 50);
    AUREA_CHECK(coverage(scale) < coverage(base) * .7f);
    vector(text::kScaleX, 100, 100, 0);
    scalar(text::kOpacity, 0);
    const auto invisible = rig.capture(640); AUREA_CHECK(coverage(invisible) < .00001f);
    scalar(text::kOpacity, 100);
    AUREA_CHECK(max_diff(base, rig.capture(640)) <= 3);
    std::filesystem::create_directories("build/reference/keyframes-2132");
    const std::string prefix = extruded ? "build/reference/keyframes-2132/text3d-" : "build/reference/keyframes-2132/text-";
    (void)write_png(prefix + "base.png", base);
    (void)write_png(prefix + "position.png", position);
    (void)write_png(prefix + "scale.png", scale);
    }
}

AUREA_TEST(Gpu, Regression2128GradientAndBevelPreserveTransparentEdges) {
    AUREA_REQUIRE_GPU();Scene s(96,64);s.comp->set_transparent_background(true);
    const auto id=s.solid(48,32,{.5f,.5f,.5f,1},48,32);const auto base=s.render();
    auto& gradient=s.add_effect(id,"aurea.color.gradient_map");
    gradient.params[0].constant=gradient.params[1].constant=gradient.params[2].constant=ParamValue::color(1,0,0,1);
    const auto red=s.render();AUREA_CHECK(red.v(48,32).x>.95f);AUREA_CHECK(red.v(48,32).y<.01f);AUREA_CHECK(red.v(0,0).w<.001f);
    gradient.params[4].constant=ParamValue::scalar(0);const auto bypass=s.render();
    for(usize i=0;i<base.px.size();++i)AUREA_CHECK_NEAR(base.px[i],bypass.px[i],.001);
    s.add_effect(id,"aurea.stylize.bevel_alpha");const auto bevel=s.render();
    f32 difference=0;
    for(usize i=0;i<base.px.size();i+=4){AUREA_CHECK_NEAR(base.px[i+3],bevel.px[i+3],.001);difference+=std::fabs(base.px[i]-bevel.px[i]);}
    AUREA_CHECK(difference>5);
    (void)write_png("build/regression-2128-bevel.png",bevel.encoded());
}

AUREA_TEST(Gpu, Regression2128NullMotionTileKeyframesReachChildren) {
    AUREA_REQUIRE_GPU();Scene s(128,72);
    const auto id=s.image(uniform_image(32,32,220,50,20),64,36);
    auto parent=s.comp->add_layer(LayerKind::Null,"null");s.comp->layer(id)->parent=parent;
    auto& fx=s.add_effect(parent,effect_keys::kMotionTile);
    fx.params[1].constant=ParamValue::scalar(50);fx.params[2].constant=ParamValue::scalar(50);
    auto& tr=s.comp->layer(parent)->tracks.get_or_create(TrackProperty::EffectParam,fx.id,param_track_key(4,0));
    tr.set(FrameIndex{0},25);tr.set(FrameIndex{30},100);for(auto& k:tr.keys)k.interp=Interpolation::Linear;
    const auto first=s.render(FrameIndex{0}),last=s.render(FrameIndex{30});
    f32 difference=0;for(usize i=0;i<first.px.size();++i)difference+=std::fabs(first.px[i]-last.px[i]);
    AUREA_CHECK(difference>100);
}

AUREA_TEST(Regression2135Gpu, CubeLutTrilinearMixAndPreviewMatchExport) {
    AUREA_REQUIRE_GPU();
    Scene s(64,64);
    const auto id=s.solid(64,64,{.2f,.4f,.6f,.5f},32,32);
    s.comp->set_transparent_background(true);
    auto cube=std::make_shared<CubeLut>(); cube->size=2; cube->dimensions=3;
    for(int b=0;b<2;++b) for(int g=0;g<2;++g) for(int r=0;r<2;++r)
        cube->values.push_back({static_cast<f32>(b),static_cast<f32>(g),static_cast<f32>(r),1}); // swap R/B
    gpu().renderer.set_cube_lookup([](void* p,AssetId)->std::shared_ptr<const CubeLut>{return *static_cast<std::shared_ptr<CubeLut>*>(p);},&cube);
    auto& fx=s.add_effect(id,effect_keys::kCubeLut);
    fx.params[0].constant.ref=AssetId{12,1}.pack(); fx.params[2].constant=ParamValue::scalar(2);
    fx.params[1].constant=ParamValue::scalar(0); const auto original=s.render();
    fx.params[1].constant=ParamValue::scalar(100); const auto graded=s.render();
    fx.params[1].constant=ParamValue::scalar(50); const auto half=s.render();
    const auto exported=s.render(FrameIndex{0},1,true);
    const auto a=original.at(32,32),b=graded.at(32,32),c=half.at(32,32);
    AUREA_CHECK_NEAR(b[0],a[2],.003); AUREA_CHECK_NEAR(b[2],a[0],.003);
    AUREA_CHECK_NEAR(b[1],a[1],.003); AUREA_CHECK_NEAR(b[3],a[3],.001);
    AUREA_CHECK_NEAR(c[0],(a[0]+b[0])*.5f,.003);
    for(usize i=0;i<half.px.size();++i) AUREA_CHECK_NEAR(half.px[i],exported.px[i],.001);
    gpu().renderer.set_cube_lookup(nullptr,nullptr);
}

AUREA_TEST(Regression2135Gpu, SceneFlareFollowsParentCameraAndCullsBehindLens) {
    AUREA_REQUIRE_GPU();
    Scene3DRig rig(320,180); const auto result=rig.e.add_light(Engine::kAddLightFlare);
    AUREA_CHECK(result.ok()); if(!result.ok())return;
    auto* comp=current_comp(rig.e); const auto id=LayerId::unpack(*result);
    auto layer=[&](){return current_comp(rig.e)->layer(id);};
    layer()->transform.position={160,90,0};
    layer()->effects[0].params[6].constant=ParamValue::scalar(0);
    layer()->effects[0].params[3].constant=ParamValue::scalar(15);
    layer()->effects[0].params[4].constant=ParamValue::scalar(0);
    const auto first=rig.capture(320); AUREA_CHECK(first.at(160,90)[0]>150);
    const auto parent=comp->add_layer(LayerKind::Null,"parent");
    comp->layer(parent)->threeD=true; comp->layer(parent)->transform.position={50,0,0};
    layer()->parent=parent;
    const auto moved=rig.capture(320); AUREA_CHECK(moved.at(210,90)[0]>150);
    AUREA_CHECK(moved.at(160,90)[0]<first.at(160,90)[0]/2);
    const auto camera=add_test_camera(rig.e,{210,90,-216},kDefaultFov180);
    const auto viewed=rig.capture(320); AUREA_CHECK(viewed.at(160,90)[0]>150);
    (void)write_png("build/reference/flare-2135.png",viewed);
    const char* path="build/reference/flare-2135.aurea";
    AUREA_CHECK(rig.e.save_project(path).ok()); AUREA_CHECK(rig.e.load_project(path).ok());
    AUREA_CHECK(rig.capture(320).rgba==viewed.rgba);
    layer()->transform.position.z=-1000;
    AUREA_CHECK(coverage(rig.capture(320))<.001f);
}

AUREA_TEST(Regression2135Gpu, ParticleBlurAmountChangesTrailIn2DAnd3D) {
    AUREA_REQUIRE_GPU();
    auto shot=[](bool threeD,f32 amount){
        Scene3DRig rig(320,180); const auto id=measuring_particles(rig.e,4,.1f,5);
        auto* l=current_comp(rig.e)->layer(LayerId::unpack(id)); l->threeD=threeD;
        l->particles.speed=600; l->particles.emitterOffset={-140,0};
        AUREA_CHECK(rig.e.set_motion_blur(id,true)); l->transform.motionBlurAmount=amount;
        seek_frame(rig.e,10); return lit_box(rig.capture(320));
    };
    for(bool threeD:{false,true}) {
        const auto off=shot(threeD,0),normal=shot(threeD,1),strong=shot(threeD,4);
        std::printf(" particle blur amount: %d, widths %u/%u/%u\n",threeD,off.w(),normal.w(),strong.w());
        AUREA_CHECK(normal.w()>off.w()+4); AUREA_CHECK(strong.w()>normal.w()+10);
        AUREA_CHECK(strong.h()<=off.h()+2);
    }
}

AUREA_TEST(Regression2135Gpu, ParticularBlurIncludesMovingLayerParentAndCamera) {
    AUREA_REQUIRE_GPU();
    auto shot=[](int moving,bool blur,u32 blurMode){
        Scene3DRig rig(320,180); const auto id=rig.e.add_particles(particular::kPresetBase);
        AUREA_CHECK(id.ok()); if(!id.ok())return Box8{};
        auto* comp=current_comp(rig.e); auto* l=comp->layer(LayerId::unpack(*id));
        auto& fx=l->effects[0]; auto set=[&](u32 p,f32 v){fx.params[p].constant=ParamValue::scalar(v);};
        for(u32 p:{particular::kVelocity,particular::kGravity,particular::kWindX,particular::kWindY,particular::kWindZ,
                   particular::kTurbulence,particular::kEmitterW,particular::kEmitterH,particular::kEmitterD,
                   particular::kFadeIn,particular::kFadeOut,particular::kSizeRandom,particular::kStretch})set(p,0);
        set(particular::kSize,5);set(particular::kSizeEnd,100);set(particular::kPreRoll,1000);set(particular::kRate,30);
        set(particular::kBlurMode,static_cast<f32>(blurMode));
        l->motionBlur=blur; comp->motion_blur().enabled=true; comp->motion_blur().shutterAngle=360;
        Layer* animated=l;
        if(moving==1) {
            auto parent=comp->add_layer(LayerKind::Null,"moving parent");
            comp->layer(LayerId::unpack(*id))->parent=parent; animated=comp->layer(parent); animated->threeD=true;
        } else if(moving==2) {
            const auto camera=add_test_camera(rig.e,{160,90,-216},kDefaultFov180);
            animated=comp->layer(LayerId::unpack(camera));
        }
        const f32 at=animated->transform.position.x;
        auto& track=animated->tracks.get_or_create(TrackProperty::PositionX);
        track.set(FrameIndex{0},at-100,Interpolation::Linear);track.set(FrameIndex{20},at+100,Interpolation::Linear);
        seek_frame(rig.e,10);return lit_box(rig.capture(320));
    };
    for(u32 blurMode:{0u,1u}) for(int moving:{0,1,2}) {
        const auto off=shot(moving,false,blurMode),on=shot(moving,true,blurMode);
        std::printf(" particular mode %u moving %d widths %u -> %u\n",blurMode,moving,off.w(),on.w());
        AUREA_CHECK(off.w()>0);AUREA_CHECK(on.w()>=off.w()+5);AUREA_CHECK(on.h()<=off.h()+2);
    }
}
// "Text Transform não funciona" (iOS): a MESMA sequência que a ponte do iOS
// emite (AureaEngine.mm addEffect → EffectAdd com índice UInt32.max; o painel
// escreve o ponto Deslocamento com EffectSetColorParam, EffectId{id, 0}, o
// vetor inteiro com o 4º componente 0) tem de mover as letras no quadro.
AUREA_TEST(Regression2136Gpu, TextTransformOffsetFromTheIosBridgeSequenceMovesTheGlyphs) {
    AUREA_REQUIRE_GPU();
    Scene3DRig rig(320, 180);
    const auto id = rig.e.add_text("AUREA");
    AUREA_CHECK(id.ok());
    if (!id.ok()) return;
    auto centroid = [](const Image8& img) {
        f64 sx = 0, sy = 0, w = 0;
        for (u32 y = 0; y < img.height; ++y)
            for (u32 x = 0; x < img.width; ++x) {
                const u8* p = img.at(x, y);
                const f64 v = (p[0] + p[1] + p[2]) / 765.0;
                if (v < 0.1) continue;
                sx += (x + 0.5) * v; sy += (y + 0.5) * v; w += v;
            }
        return std::array<f64, 3>{w > 0 ? sx / w : -1, w > 0 ? sy / w : -1, w};
    };
    const auto before = centroid(rig.capture(320));
    AUREA_CHECK(before[2] > 50);
    Command add; add.type = CommandType::EffectAdd;
    add.effect_add.layer = LayerId::unpack(*id);
    add.effect_add.effectType = effect_type_id(text::kTransformEffect);
    add.effect_add.index = 0xFFFFFFFFu;
    AUREA_CHECK_EQ(rig.e.submit_commands(&add, 1, nullptr, 0), 1u);
    const auto added = centroid(rig.capture(320));
    AUREA_CHECK_EQ(rig.e.query_text_animators(*id, nullptr, 0), 1u);
    AUREA_CHECK_NEAR(added[0], before[0], 1.0);
    AUREA_CHECK_NEAR(added[1], before[1], 1.0);
    AUREA_CHECK(rig.e.set_text_anim_param(*id, 0, text::kPosX, 30.0f));
    AUREA_CHECK(rig.e.set_text_anim_param(*id, 0, text::kPosY, 12.0f));
    const auto moved = centroid(rig.capture(320));
    std::printf(" text transform centroid %.1f,%.1f -> %.1f,%.1f\n", before[0], before[1], moved[0], moved[1]);
    AUREA_CHECK_NEAR(moved[0] - before[0], 30.0, 2.0);
    AUREA_CHECK_NEAR(moved[1] - before[1], 12.0, 2.0);
}
#endif

// =============================================================================
// Emulador CRT · Tremor dissolvente · Mapa de deslocamento
// =============================================================================
namespace {
f32 image_diff(const FloatImage& a, const FloatImage& b) {
    f32 d = 0.0f;
    for (usize k = 0; k < a.px.size() && k < b.px.size(); ++k) d = std::fmax(d, std::fabs(a.px[k] - b.px[k]));
    return d;
}
u32 changed_pixels(const FloatImage& a, const FloatImage& b, f32 tol = 0.02f) {
    u32 n = 0;
    for (usize k = 0; k + 3 < a.px.size() && k + 3 < b.px.size(); k += 4) {
        f32 d = 0.0f;
        for (int c = 0; c < 4; ++c) d = std::fmax(d, std::fabs(a.px[k + c] - b.px[k + c]));
        n += d > tol ? 1u : 0u;
    }
    return n;
}
/// Rampa horizontal no vermelho (codificado: x·255/(w−1)), verde e azul fixos.
ImagePixels red_ramp(u32 w, u32 h) {
    ImagePixels px = uniform_image(w, h, 0, 40, 40);
    for (u32 y = 0; y < h; ++y)
        for (u32 x = 0; x < w; ++x) px.rgba[(static_cast<usize>(y) * w + x) * 4] = static_cast<u8>(x * 255 / (w - 1));
    return px;
}
} // namespace

AUREA_TEST(Gpu, CrtEmulatorCurvesTheScreenAndAnimatesByTime) {
    AUREA_REQUIRE_GPU();
    Scene s(96, 96);
    const LayerId id = s.image(reference_image(96, 96), 48, 48);
    const FloatImage plain = s.render(FrameIndex{10});
    EffectInstance& e = s.add_effect(id, effect_keys::kCrtEmulator);
    e.params[0].constant = ParamValue::scalar(80.0f);   // curvatura forte: cantos fora da tela
    const FloatImage a = s.render(FrameIndex{10});
    const FloatImage again = s.render(FrameIndex{10});
    const FloatImage later = s.render(FrameIndex{11});
    const Image8 enc = a.encoded();
    const u8* corner = enc.at(1, 1);
    const u8* middle = enc.at(30, 48);
    std::printf("    crt: mudou %u px; canto (%u,%u,%u); mesmo quadro %.5f; quadro seguinte %.4f\n", changed_pixels(a, plain),
                corner[0], corner[1], corner[2], image_diff(a, again), image_diff(a, later));
    AUREA_CHECK(changed_pixels(a, plain) > 96u * 96u / 4u);
    AUREA_CHECK_MSG(corner[0] < 6 && corner[1] < 6 && corner[2] < 6, "o canto da tela curva devia ser preto");
    AUREA_CHECK_MSG(middle[0] + middle[1] + middle[2] > 30, "o meio da tela devia ter imagem");
    AUREA_CHECK_MSG(image_diff(a, again) < 1e-4f, "o mesmo instante devia dar o mesmo quadro");
    AUREA_CHECK_MSG(image_diff(a, later) > 0.004f, "cintilação/ruído deviam andar com o tempo");
    e.params[16].constant = ParamValue::scalar(0.0f);   // mistura 0 = a camada intacta
    AUREA_CHECK(image_diff(s.render(FrameIndex{10}), plain) < 0.004f);
}

AUREA_TEST(Gpu, DissolveShakeBreaksTheLayerAndAnimatesByTime) {
    AUREA_REQUIRE_GPU();
    Scene s(96, 96);
    const LayerId id = s.image(reference_image(64, 64), 48, 48);
    const FloatImage plain = s.render(FrameIndex{0});
    EffectInstance& e = s.add_effect(id, effect_keys::kDissolveShake);
    const FloatImage a = s.render(FrameIndex{12});
    const FloatImage again = s.render(FrameIndex{12});
    const FloatImage later = s.render(FrameIndex{20});
    std::printf("    tremor dissolvente: mudou %u px; mesmo quadro %.5f; outro quadro %u px\n", changed_pixels(a, plain),
                image_diff(a, again), changed_pixels(a, later));
    AUREA_CHECK(changed_pixels(a, plain) > 600u);
    AUREA_CHECK_MSG(image_diff(a, again) < 1e-4f, "o mesmo instante devia dar o mesmo quadro");
    AUREA_CHECK_MSG(changed_pixels(a, later) > 300u, "o tremor devia andar sozinho com o tempo");
    // Dissolução total, sem tremor: a camada some quase toda (fragmentos
    // soltos somem ou ficam meio transparentes), mas não vira outra coisa.
    e.params[0].constant = ParamValue::scalar(0.0f);
    e.params[2].constant = ParamValue::scalar(100.0f);
    e.params[6].constant = ParamValue::scalar(100.0f);
    const FloatImage gone = s.render(FrameIndex{12});
    const Vec4 mg = gone.mean(), mp = plain.mean();
    std::printf("    dissolucao total: brilho medio %.4f (antes %.4f)\n", mg.x + mg.y + mg.z, mp.x + mp.y + mp.z);
    AUREA_CHECK_MSG(mg.x + mg.y + mg.z < (mp.x + mp.y + mp.z) * 0.5f, "dissolução 100% devia apagar a maior parte");
    // Sem tremor e sem dissolução, é a camada intacta (identidade).
    e.params[2].constant = ParamValue::scalar(0.0f);
    AUREA_CHECK(image_diff(s.render(FrameIndex{12}), plain) < 0.004f);
}

AUREA_TEST(Gpu, DisplacementMapUsesAnotherLayerWithSignAndMagnitude) {
    AUREA_REQUIRE_GPU();
    Scene s(128, 32);
    const LayerId target = s.image(red_ramp(128, 32), 64, 16);
    // A camada-mapa fica ESCONDIDA (olho desligado): só serve de mapa.
    const LayerId map = s.image(uniform_image(128, 32, 255, 128, 128), 64, 16);
    s.comp->layer(map)->visible = false;
    // A camada-alvo por cima de tudo.
    s.comp->reorder_layer(target, s.comp->order().size() - 1);
    EffectInstance& e = s.add_effect(target, effect_keys::kDisplacementMap);
    e.params[0].constant.ref = map.pack();
    e.params[0].constant.v[0] = static_cast<f32>(map.index);
    e.params[2].constant = ParamValue::scalar(5.0f);    // vertical desligado
    e.params[3].constant = ParamValue::scalar(10.0f);
    auto shift_at = [](const FloatImage& img, u32 x) {
        const Image8 enc = img.encoded();
        const f32 src = static_cast<f32>(enc.at(x, 16)[0]) * 127.0f / 255.0f;
        return static_cast<f32>(x) - src;   // saída em x mostra a entrada em x − d
    };
    // Branco com máximo +10: a imagem anda 10 px para a direita.
    const FloatImage white = s.render();
    const f32 dWhite = shift_at(white, 64);
    // Máximo −10: para a esquerda.
    e.params[3].constant = ParamValue::scalar(-10.0f);
    const f32 dNeg = shift_at(s.render(), 64);
    // Mapa cinza 75% (191) com +10: metade, 5 px.
    s.images[s.comp->layer(map)->source.pack()] = uniform_image(128, 32, 191, 128, 128);
    gpu().renderer.release_project_resources();
    e.params[3].constant = ParamValue::scalar(10.0f);
    const f32 dHalf = shift_at(s.render(), 64);
    std::printf("    mapa de deslocamento: branco %+.2f, maximo negativo %+.2f, cinza 75%% %+.2f px\n", dWhite, dNeg, dHalf);
    AUREA_CHECK_NEAR(dWhite, 10.0, 1.0);
    AUREA_CHECK_NEAR(dNeg, -10.0, 1.0);
    AUREA_CHECK_NEAR(dHalf, 5.0, 1.0);

    // Mapa em DEGRADÊ (a mesma rampa): o deslocamento vai de −máx a +máx
    // ao longo de x — d(x) = (x/127 − 0,5)·2·16.
    s.images[s.comp->layer(map)->source.pack()] = red_ramp(128, 32);
    gpu().renderer.release_project_resources();
    e.params[3].constant = ParamValue::scalar(16.0f);
    const FloatImage ramp = s.render();
    for (u32 x : {24u, 64u, 104u}) {
        const f32 want = (static_cast<f32>(x) / 127.0f - 0.5f) * 32.0f;
        const f32 got = shift_at(ramp, x);
        std::printf("    degradê x=%u: esperado %+.2f, medido %+.2f\n", x, want, got);
        AUREA_CHECK_NEAR(got, want, 1.2);
    }
    // O mapa visível desloca igual (e aparece por baixo, coberto pela alvo).
    s.comp->layer(map)->visible = true;
    AUREA_CHECK(image_diff(s.render(), ramp) < 0.01f);
    s.comp->layer(map)->visible = false;

    // O mapa no MESMO instante: fora do tempo da camada-mapa, nada anda.
    s.comp->layer(map)->start = FrameIndex{10};
    const f32 before = shift_at(s.render(FrameIndex{0}), 104);
    const f32 during = shift_at(s.render(FrameIndex{20}), 104);
    std::printf("    mapa ausente %+.2f, presente %+.2f px\n", before, during);
    AUREA_CHECK_NEAR(before, 0.0, 1.0);
    AUREA_CHECK_NEAR(during, (104.0f / 127.0f - 0.5f) * 32.0f, 1.2);
    s.comp->layer(map)->start = FrameIndex{0};

    // Export (qualidade final) dá o mesmo do preview.
    AUREA_CHECK(image_diff(s.render(FrameIndex{0}, 1, true), ramp) < 0.01f);

    // Sem camada: o mapa é a própria camada (vermelho da rampa → o mesmo d(x)).
    e.params[0].constant = ParamValue::scalar(-1.0f);
    e.params[0].constant.ref = 0;
    const FloatImage own = s.render();
    AUREA_CHECK(changed_pixels(own, ramp) < 128u * 32u / 8u);
}

// Feedback 10/12 ("Displacement Map com uma camada de degradê não faz nada"): o
// mapa é uma camada de FORMA com o efeito Degradê radial (mancha branca suave
// no preto), escondida e ACIMA do vídeo, como no After Effects. Branco empurra
// +máx, preto −máx, cinza 50 % parado.
AUREA_TEST(Gpu, DisplacementMapReadsAHiddenRadialGradientShapeLayer) {
    AUREA_REQUIRE_GPU();
    Scene s(128, 128);
    const LayerId target = s.image(red_ramp(128, 128), 64, 64);
    const FloatImage plain = s.render();
    const LayerId map = s.solid(128, 128, Vec4{1, 1, 1, 1}, 64, 64);
    EffectInstance& g = s.add_effect(map, effect_keys::kGradientRamp);
    g.params[0].constant = ParamValue::scalar(1.0f);                       // radial
    g.params[1].constant = ParamValue::vec2(0.5f, 0.5f);                   // centro
    g.params[2].constant = ParamValue::vec2(0.5f, 0.0f);                   // raio 64 px
    g.params[3].constant = ParamValue::color(1.0f, 1.0f, 1.0f, 1.0f);      // branco no centro
    g.params[4].constant = ParamValue::color(0.0f, 0.0f, 0.0f, 1.0f);      // preto na borda
    s.comp->layer(map)->visible = false;
    s.comp->reorder_layer(map, s.comp->order().size() - 1);                 // acima do vídeo
    EffectInstance& e = s.add_effect(target, effect_keys::kDisplacementMap);
    e.params[0].constant.ref = map.pack();
    e.params[0].constant.v[0] = static_cast<f32>(map.index);
    e.params[1].constant = ParamValue::scalar(3.0f);    // horizontal: luminância
    e.params[2].constant = ParamValue::scalar(5.0f);    // vertical desligado (medida só em x)
    e.params[3].constant = ParamValue::scalar(16.0f);
    const FloatImage out = s.render();
    auto shift_at = [](const FloatImage& img, u32 x, u32 y) {
        const Image8 enc = img.encoded();
        return static_cast<f32>(x) - static_cast<f32>(enc.at(x, y)[0]) * 127.0f / 255.0f;
    };
    const f32 centre = shift_at(out, 64, 64), edge = shift_at(out, 64, 4);
    std::printf("    degradê radial como mapa: mudou %u px; centro %+.2f px, borda %+.2f px\n",
                changed_pixels(out, plain), centre, edge);
    AUREA_CHECK_MSG(changed_pixels(out, plain) > 128u * 128u / 4u, "o mapa em degradê devia deformar a imagem");
    AUREA_CHECK_NEAR(centre, 16.0, 2.0);    // branco: +máx
    AUREA_CHECK(edge < -4.0f);              // perto do preto: para o outro lado
    // O mapa escondido não aparece: fora o deslocamento, a imagem é a de baixo.
    AUREA_CHECK(out.mean().y < 0.25f);

    // O mesmo mapa feito pelo PREENCHIMENTO em degradê radial da forma (o que
    // o painel de aparência da forma cria), e depois como camada 3D.
    for (int variant = 0; variant < 2; ++variant) {
        s.comp->layer(map)->effects.clear();
        ShapeData& sh = s.comp->layer(map)->shape;
        sh.fillKind = 1;
        sh.gradType = 1;
        sh.gradStart = Vec2{0.5f, 0.5f};
        sh.gradEnd = Vec2{0.5f, 0.0f};
        sh.gradColor0 = Vec4{1, 1, 1, 1};
        sh.gradColor1 = Vec4{0, 0, 0, 1};
        s.comp->layer(map)->threeD = variant == 1;
        const FloatImage fill = s.render();
        const f32 c = shift_at(fill, 64, 64), b = shift_at(fill, 64, 4);
        std::printf("    preenchimento radial%s: mudou %u px; centro %+.2f px, borda %+.2f px\n",
                    variant ? " (3D)" : "", changed_pixels(fill, plain), c, b);
        AUREA_CHECK_MSG(changed_pixels(fill, plain) > 128u * 128u / 4u, "o preenchimento em degradê devia deformar a imagem");
        AUREA_CHECK_NEAR(c, 16.0, 2.0);
        AUREA_CHECK(b < -4.0f);
    }
    // Escondido pela OPACIDADE 0 (olho ligado): ainda é o mapa (o AE ignora a
    // opacidade da camada do mapa) e continua sem aparecer.
    s.comp->layer(map)->threeD = false;
    s.comp->layer(map)->visible = true;
    s.comp->layer(map)->transform.opacity = 0.0f;
    const FloatImage faded = s.render();
    const f32 fc = shift_at(faded, 64, 64);
    std::printf("    mapa com opacidade 0: mudou %u px; centro %+.2f px\n", changed_pixels(faded, plain), fc);
    AUREA_CHECK(changed_pixels(faded, plain) > 128u * 128u / 4u);
    AUREA_CHECK_NEAR(fc, 16.0, 2.0);
    AUREA_CHECK(faded.mean().y < 0.25f);
}

// "3D null movement overlaps once u turn on motion blur" (beta 2137): faces de
// um cubo feito de camadas 2D em 3D, filhas de um nulo 3D que anda. Com o
// desfoque ligado elas saíam da cena 3D e eram desenhadas na ordem da PILHA —
// a face de trás aparecia por cima da da frente. Agora ficam na cena (com
// profundidade) e cada sub-quadro do obturador leva o plano na matriz dele.
AUREA_TEST(Regression2137Gpu, BlurredPlanesIn3DKeepDepthOrderUnderAMovingNull) {
    AUREA_REQUIRE_GPU();
    struct Shot { Image8 img; f32 cover = 0.0f; };
    auto shot = [](bool blur) {
        Scene3DRig rig(256, 256);
        Composition* comp = current_comp(rig.e);
        const LayerId nul = comp->add_layer(LayerKind::Null, "nulo 3D");
        Layer* n = comp->layer(nul);
        n->threeD = true;
        const f32 x0 = n->transform.position.x;
        auto& track = n->tracks.get_or_create(TrackProperty::PositionX);
        track.set(FrameIndex{0}, x0 - 60.0f, Interpolation::Linear);
        track.set(FrameIndex{20}, x0 + 60.0f, Interpolation::Linear);
        // Frente (vermelha, perto da câmera) EMBAIXO na pilha; fundo (azul) em cima.
        auto add = [&](Vec4 color, f32 z) {
            auto id = rig.e.add_shape(10);
            AUREA_CHECK(id.ok());
            Layer* l = current_comp(rig.e)->layer(LayerId::unpack(*id));
            l->shape.fillColor = color;
            l->threeD = true;
            l->transform.position.z = z;
            l->parent = nul;
            if (blur) AUREA_CHECK(rig.e.set_motion_blur(*id, true));
        };
        add(Vec4{1, 0, 0, 1}, -150.0f);
        add(Vec4{0, 0, 1, 1}, 150.0f);
        comp->motion_blur().shutterAngle = 180.0f;
        seek_frame(rig.e, 10);
        Shot s;
        s.img = rig.capture(256);
        s.cover = coverage(s.img);
        return s;
    };
    const Shot off = shot(false), on = shot(true);
    const u8* a = off.img.at(128, 128);
    const u8* b = on.img.at(128, 128);
    std::printf("    planos 3D com desfoque: centro sem (%u,%u,%u) com (%u,%u,%u), cobertura %.3f/%.3f\n",
                a[0], a[1], a[2], b[0], b[1], b[2], off.cover, on.cover);
    AUREA_CHECK(a[0] > 200 && a[2] < 40);   // a frente na frente, sem desfoque
    AUREA_CHECK(b[0] > 200 && b[2] < 40);   // ...e com desfoque (antes: azul por cima)
    AUREA_CHECK(on.cover > off.cover);      // o rastro alarga a área pintada
    AUREA_CHECK(shot(true).img.rgba == on.img.rgba);   // determinístico
}

// "Adjustment layer blending not working" + "masking just cuts out the layer"
// (beta 2137): o modo de mistura da camada de ajuste era ignorado (sempre
// Normal) e a máscara dela não limitava a área do efeito.
AUREA_TEST(Regression2137Gpu, AdjustmentLayerHonoursBlendModeAndMask) {
    AUREA_REQUIRE_GPU();
    const Vec3 a = lin3(0.3f, 0.2f, 0.1f);
    auto run = [&](BlendMode mode, bool masked) {
        Scene s(64, 64);
        s.solid(64, 64, Vec4{0.3f, 0.2f, 0.1f, 1}, 32, 32);
        const LayerId adj = s.solid(64, 64, Vec4{1, 0, 1, 1}, 32, 32);
        Layer* l = s.comp->layer(adj);
        l->adjustment = true;
        l->blendMode = mode;
        if (masked) {
            Mask m;
            m.id = 1;
            for (Vec2 p : {Vec2{0, 0}, Vec2{32, 0}, Vec2{32, 64}, Vec2{0, 64}}) m.points.push_back(MaskPoint{p, {}, {}});
            l->masks.push_back(std::move(m));
        }
        s.add_effect(adj, effect_keys::kExposure).params[0].constant.v[0] = 1.0f;   // ×2 linear
        return s.render();
    };
    const FloatImage normal = run(BlendMode::Normal, false);
    const FloatImage darken = run(BlendMode::Darken, false);
    const FloatImage lighten = run(BlendMode::Lighten, false);
    const FloatImage masked = run(BlendMode::Normal, true);
    std::printf("    ajuste: normal %.4f escurecer %.4f clarear %.4f | máscara dentro %.4f fora %.4f a=%.3f (esperado %.4f / %.4f)\n",
                normal.v(32, 32).x, darken.v(32, 32).x, lighten.v(32, 32).x, masked.v(8, 32).x, masked.v(56, 32).x,
                masked.v(56, 32).w, a.x * 2, a.x);
    AUREA_CHECK(near4(normal.v(32, 32), Vec4{a.x * 2, a.y * 2, a.z * 2, 1}, 0.006f));
    AUREA_CHECK(near4(darken.v(32, 32), Vec4{a.x, a.y, a.z, 1}, 0.006f));        // min(fundo, 2×fundo) = fundo
    AUREA_CHECK(near4(lighten.v(32, 32), Vec4{a.x * 2, a.y * 2, a.z * 2, 1}, 0.006f));
    AUREA_CHECK(near4(masked.v(8, 32), Vec4{a.x * 2, a.y * 2, a.z * 2, 1}, 0.006f));   // dentro: efeito
    AUREA_CHECK(near4(masked.v(56, 32), Vec4{a.x, a.y, a.z, 1}, 0.006f));             // fora: fundo intacto (não recortado)
}

// "Arruma o blur de movimento — lógica do AE: (ângulo/360) × (1/fps)" (beta
// 2137): o rastro tem o comprimento do obturador e também vale para o
// movimento que vem do efeito Transform (dobrado na matriz). Antes só o
// transform da camada entrava nas amostras; o Transform animado saía nítido.
AUREA_TEST(MotionBlurGpu, PhaseMovesTheExposureWithoutChangingItsEnergy) {
    AUREA_REQUIRE_GPU();
    auto render = [](f32 phase) {
        Scene scene(128,64);
        const auto id = scene.solid(10,10,Vec4{1,1,1,1},64,32);
        auto* layer = scene.comp->layer(id); layer->motionBlur = true;
        auto& track = layer->tracks.get_or_create(TrackProperty::PositionX);
        track.set(FrameIndex{0},14); track.set(FrameIndex{10},114);
        auto& mb = scene.comp->motion_blur(); mb.enabled = true; mb.samples = 16;
        mb.shutterAngle = 360; mb.shutterPhase = phase;
        return scene.render(FrameIndex{5},1,true);
    };
    auto moment = [](const FloatImage& img) {
        f64 energy=0,moment=0;
        for(u32 y=0;y<img.height;++y)for(u32 x=0;x<img.width;++x){const f64 v=img.v(x,y).x;energy+=v;moment+=v*(x+.5);}
        return std::pair<f64,f64>{energy,moment/std::max(energy,1e-9)};
    };
    const auto centered=moment(render(-180)),forward=moment(render(0)),backward=moment(render(-360));
    AUREA_CHECK_NEAR(forward.second-centered.second,5.,.35);
    AUREA_CHECK_NEAR(centered.second-backward.second,5.,.35);
    AUREA_CHECK_NEAR(forward.first/centered.first,1.,.015);
    AUREA_CHECK_NEAR(backward.first/centered.first,1.,.015);
}

AUREA_TEST(MotionBlurGpu, TextOverlapAndOpposingGlyphLayerMotionKeepTheOriginalImage) {
    AUREA_REQUIRE_GPU();
    Scene3DRig rig(320,180);
    const auto id=rig.e.add_text("WW"); AUREA_CHECK(id.ok()); if(!id.ok())return;
    AUREA_CHECK_EQ(rig.e.add_text_animator(*id,kTextPropPosition),0);
    auto* comp=rig.e.project()->timeline().composition(rig.e.project()->timeline().current());
    auto* layer=comp->layer(LayerId::unpack(*id));
    layer->text.size=70; layer->text.tracking=-48;
    auto describe = [&](const char* label) {
        FrameSnapshot snapshot;
        RenderSettings settings; settings.finalQuality = true;
        rig.e.renderer().prepare(*comp, *rig.e.project(), FrameIndex{5}, nullptr, nullptr, nullptr,
            settings, 1000, 0, DecodeMode::Still, 1.f, snapshot);
        for (const auto& text : snapshot.layers) if (text.source.kind == LayerSource::Kind::Text) {
            std::printf("    %s: source %ux%u scale %.3f sets %u matrices %zu shift %.5f %.5f\n", label,
                text.source.width, text.source.height, text.texelScale, text.source.glyphSets, text.blurMatrices.size(),
                text.blurSourceTransform.col[3].x, text.blurSourceTransform.col[3].y);
            if (text.source.glyphCount && text.source.glyphFirst < snapshot.glyphs.size()) {
                const auto& glyph = snapshot.glyphs[text.source.glyphFirst];
                std::printf("      glyph %.5f %.5f matrix %.5f %.5f layer %.5f %.5f\n", glyph.rect.x, glyph.rect.y,
                    glyph.xform.col[3].x, glyph.xform.col[3].y, text.compFromLayer.col[3].x, text.compFromLayer.col[3].y);
            }
        }
    };
    seek_frame(rig.e,5);
    const Image8 sharp=rig.capture(320);
    describe("sharp");
    // The two authored translations cancel even before enabling exposure.
    // A fixed 2x2 SDF derivative quad used to change coverage at odd pixels.
    layer->text.animators[0].position.x = 1.f;
    layer->transform.position.x -= 1.f;
    const Image8 compensatedPixel = rig.capture(320);
    AUREA_CHECK(max_diff(sharp, compensatedPixel) <= 5);
    layer->text.animators[0].position.x = 0.f;
    layer->transform.position.x += 1.f;
    const Vec3 originalScale = layer->transform.scale;
    const Vec3 originalPosition = layer->transform.position;
    for (f32 scale : {.5f, 1.5f}) {
        layer->transform.scale = Vec3{scale, scale, 1};
        const Image8 scaled = rig.capture(320);
        layer->text.animators[0].position.x = 1.f;
        layer->transform.position.x = originalPosition.x - scale;
        const Image8 compensated = rig.capture(320);
        AUREA_CHECK(max_diff(scaled, compensated) <= 5);
        layer->text.animators[0].position.x = 0.f;
        layer->transform.position = originalPosition;
    }
    layer->transform.scale = originalScale;
    AUREA_CHECK(rig.e.set_motion_blur(*id,true));
    const Image8 stillBlur=rig.capture(320);
    describe("stillBlur");
    AUREA_CHECK(max_diff(sharp,stillBlur)<=4);
    const f32 x=layer->transform.position.x;
    auto& world=layer->tracks.get_or_create(TrackProperty::PositionX);
    world.set(FrameIndex{0},x+320);world.set(FrameIndex{10},x-320);
    auto& glyph=layer->tracks.get_or_create(TrackProperty::TextAnimParam,0,text::kPosX);
    glyph.set(FrameIndex{0},-320);glyph.set(FrameIndex{10},320);
    const Image8 cancelledMotion=rig.capture(320);
    describe("cancelledMotion");
    std::printf("    text diff compensated1px %u still %u cancelled %u coverage %.6f %.6f\n", max_diff(sharp, compensatedPixel),
        max_diff(sharp, stillBlur), max_diff(sharp, cancelledMotion), coverage(sharp), coverage(cancelledMotion));
    if (max_diff(sharp, cancelledMotion) > 5) {
        (void)write_png("text-motion-sharp.png", sharp);
        (void)write_png("text-motion-cancelled.png", cancelledMotion);
    }
    // At every subframe the opposite motions cancel. A convolution of two
    // independently blurred images instead produces a wide, faint trail.
    AUREA_CHECK(max_diff(sharp,cancelledMotion)<=5);
    AUREA_CHECK_NEAR(coverage(cancelledMotion),coverage(sharp),.008);
}

AUREA_TEST(MotionBlurGpu, ZoomBlurRespectsSharpObjectsInTheSameScene) {
    AUREA_REQUIRE_GPU();
    Scene3DRig rig(320,180);
    ModelImport source; source.path=write_triangle_gltf(true,1,0,0);
    const auto moving=rig.e.import_model(source); const auto sharp=rig.e.import_model(source);
    AUREA_CHECK(moving.ok()&&sharp.ok());if(!moving.ok()||!sharp.ok())return;
    const auto camera=rig.e.add_camera();AUREA_CHECK(camera.ok());if(!camera.ok())return;
    auto* comp=rig.e.project()->timeline().composition(rig.e.project()->timeline().current());
    for(auto id:{*moving,*sharp}){auto* layer=comp->layer(LayerId::unpack(id));layer->model.unitScale*=.16f;}
    comp->layer(LayerId::unpack(*sharp))->transform.position.x=105;
    comp->layer(LayerId::unpack(*moving))->transform.position.x=215;
    auto& zoom=comp->layer(LayerId::unpack(*camera))->tracks.get_or_create(TrackProperty::FocalLength);
    zoom.set(FrameIndex{0},24);zoom.set(FrameIndex{2},72);
    seek_frame(rig.e,1);
    const auto before=rig.capture(320);
    AUREA_CHECK(rig.e.set_motion_blur(*moving,true));
    AUREA_CHECK(rig.e.set_motion_blur_settings(true,360,-180,8,32));
    const auto after=rig.capture(320);
    u32 left=0,right=0;
    for(u32 y=0;y<180;++y)for(u32 x=0;x<320;++x)for(u32 c=0;c<3;++c){
        const u32 difference=static_cast<u32>(std::abs(before.at(x,y)[c]-after.at(x,y)[c]));
        if(x<155)left=std::max(left,difference);else right=std::max(right,difference);
    }
    AUREA_CHECK(left<=3);AUREA_CHECK(right>15);
    AUREA_CHECK(rig.e.set_layer_motion_blur_length(*moving,0));
    AUREA_CHECK(max_diff(before,rig.capture(320))<=3);
}

AUREA_TEST(Regression2137Gpu, MotionBlurFollowsTheTransformEffectWithTheAeShutter) {
    AUREA_REQUIRE_GPU();
    auto trail = [](bool viaEffect, bool blur, f32 angle) {
        Scene s(96, 48);
        const LayerId id = s.solid(8, 8, Vec4{1, 1, 1, 1}, 20, 24);
        Layer* l = s.comp->layer(id);
        if (viaEffect) {
            auto& fx = s.add_effect(id, effect_keys::kTransform);
            const f32 p0 = fx.params[1].constant.v[0];
            Track& t = l->tracks.get_or_create(TrackProperty::EffectParam, fx.id, param_track_key(1, 0));
            (void)t.set(FrameIndex{0}, p0);
            (void)t.set(FrameIndex{10}, p0 + 7.5f);   // 7,5 × 8 px = 60 px: 6 px por quadro
        } else {
            Track& x = l->tracks.get_or_create(TrackProperty::PositionX);
            (void)x.set(FrameIndex{0}, 20.0f);
            (void)x.set(FrameIndex{10}, 80.0f);
        }
        l->motionBlur = blur;
        MotionBlurSettings& mb = s.comp->motion_blur();
        mb.enabled = true;
        mb.shutterAngle = angle;
        mb.samples = 32;
        mb.previewSamples = 32;
        const FloatImage img = s.render(FrameIndex{5}, 1, true);
        u32 lit = 0;
        for (u32 xx = 0; xx < img.width; ++xx) lit += img.v(xx, 24).x > 0.01f ? 1u : 0u;
        return lit;
    };
    const u32 sharp = trail(true, false, 180), fx180 = trail(true, true, 180), fx360 = trail(true, true, 360);
    const u32 tr180 = trail(false, true, 180);
    std::printf("    rastro do Transform: nítido %u px, 180° %u px, 360° %u px (transform da camada 180° %u px)\n",
                sharp, fx180, fx360, tr180);
    AUREA_CHECK(sharp >= 7 && sharp <= 9);
    // 180° a 6 px/quadro = 3 px de rastro; 360° = 6 px (AE: ângulo/360 do quadro).
    AUREA_CHECK(fx180 >= sharp + 2 && fx180 <= sharp + 4);
    AUREA_CHECK(fx360 >= sharp + 5 && fx360 <= sharp + 7);
    AUREA_CHECK(fx180 + 1 >= tr180 && fx180 <= tr180 + 1);   // o mesmo rastro do transform da camada
}

// Beta 2026-10-03: "não consigo editar profundidade e chanfro do texto 3D".
// O mesmo caminho das bridges (query_text3d → muda um campo → set_text3d)
// tem de mudar a malha (Z, vértices) E a imagem, também com letras animadas.
AUREA_TEST(Gpu, Text3DDepthAndBevelEditsReachTheFrame) {
    Scene3DRig rig(320, 180);
    scene3d::Text3DSpec spec;
    spec.content = "AB";
    spec.color = Vec4{0.85f, 0.85f, 0.88f, 1.0f};
    const Result<u64> id = rig.e.add_text3d(spec);
    AUREA_CHECK(id.ok());
    if (!id.ok()) return;
    auto mesh = [&]() {
        Composition* c = rig.e.project()->timeline().composition(rig.e.project()->timeline().current());
        const Layer* l = c->layer(LayerId::unpack(*id));
        return rig.e.model_asset(l->model.scene.pack());
    };
    auto edit = [&](auto change) {
        scene3d::Text3DSpec s;
        AUREA_CHECK(rig.e.query_text3d(*id, s));
        change(s);
        AUREA_CHECK(rig.e.set_text3d(*id, s).ok());
    };
    auto vertices = [](const scene3d::SceneAsset& a) {
        usize n = 0;
        for (const auto& m : a.meshes) for (const auto& p : m.primitives) n += p.positions.size();
        return n;
    };
    for (int pass = 0; pass < 2; ++pass) {
        const Image8 base = rig.capture(320);
        const auto before = mesh();
        AUREA_CHECK(before != nullptr);
        if (!before) return;
        edit([](scene3d::Text3DSpec& s) { s.depth = 2.0f; });
        const auto deep = mesh();
        const Image8 deepImg = rig.capture(320);
        edit([](scene3d::Text3DSpec& s) { s.bevel = true; s.bevelWidth = 0.06f; s.bevelDepth = 0.06f; });
        const auto bevel = mesh();
        const Image8 bevelImg = rig.capture(320);
        std::printf("\n    passo %d: cobertura %.3f, z %.3f -> %.3f, vertices %zu -> %zu, dif imagem prof %u chanfro %u",
                    pass, static_cast<double>(coverage(base)), static_cast<double>(before->bounds.extent().z), static_cast<double>(deep->bounds.extent().z),
                    vertices(*deep), vertices(*bevel), max_diff(base, deepImg), max_diff(deepImg, bevelImg));
        AUREA_CHECK(deep->bounds.extent().z > before->bounds.extent().z * 4.0f);
        AUREA_CHECK(vertices(*bevel) > vertices(*deep));
        AUREA_CHECK(max_diff(base, deepImg) > 20);
        AUREA_CHECK(max_diff(deepImg, bevelImg) > 20);
        // O chanfro PADRÃO (o que o "Ligar" do painel usa) também aparece de frente.
        edit([](scene3d::Text3DSpec& s) { s.depth = 0.25f; s.bevel = false; });
        const Image8 plain = rig.capture(320);
        edit([](scene3d::Text3DSpec& s) { s.bevel = true; s.bevelWidth = 0.02f; s.bevelDepth = 0.02f; });
        const Image8 defaultBevel = rig.capture(320);
        u32 changed = 0;
        for (usize i = 0; i + 3 < plain.rgba.size(); i += 4)
            if (std::abs(int(plain.rgba[i]) - int(defaultBevel.rgba[i])) > 12) ++changed;
        std::printf("\n    chanfro padrao de frente: dif %u, %u pixels mudaram", max_diff(plain, defaultBevel), changed);
        AUREA_CHECK(max_diff(plain, defaultBevel) > 20);
        // De volta ao padrão e de novo com as letras animadas (nós por letra).
        edit([](scene3d::Text3DSpec& s) { s.depth = 0.25f; s.bevel = false; });
        if (pass == 0) {
            AUREA_CHECK(rig.e.apply_text3d_anim(*id, 0, 0, 0, 1.0f, 60.0f));
            // Depois da entrada (1 s): as letras paradas e inteiras na tela.
            Command seek;
            seek.type = CommandType::PlaybackSeek;
            seek.seek.time = tick_at(FrameIndex{60}, 30.0);
            AUREA_CHECK(rig.e.apply_command(seek).ok());
        }
    }
}
#include "MotionExtrasGpu.inl"
#include "PreviewCacheGpu.inl"
#include "TextOutlineGpu.inl"
#include "ImmediateUploadGpu.inl"
#include "HostRingGpu.inl"
#include "VulkanAllocationFailure.inl"
#include "VulkanRecoveryGpu.inl"
#include "FrameGraphSegmentsGpu.inl"
#include "VulkanMemoryPackingGpu.inl"
#include "TextureRetirementGpu.inl"

AUREA_TEST(MotionBlurGpu, FloorReflectionKeepsPerInstanceCamera) {
    AUREA_REQUIRE_GPU();
    constexpr u32 width = 384, height = 216;
    for (const bool unlit : {true, false}) {
        Scene3DRig rig(width, height);
        ModelImport source;
        source.path = write_triangle_gltf(true, 1, 0, 0, unlit);
        const auto model = rig.e.import_model(source);
        AUREA_CHECK(model.ok()); if (!model.ok()) return;
        auto* comp = rig.e.project()->timeline().composition(rig.e.project()->timeline().current());
        auto* layer = comp->layer(LayerId::unpack(*model));
        layer->model.unitScale *= .35f;
        layer->transform.position.x = 130;
        comp->post_process().bloom = false;
        const Image8 bare = rig.capture(width);
        u32 bottom = 0;
        for (u32 y = 0; y < height; ++y) for (u32 x = 0; x < width; ++x)
            if (bare.at(x,y)[0] > bare.at(x,y)[1] + 20) bottom = std::max(bottom, y);
        AUREA_CHECK(bottom > height / 2 && bottom + 15 < height);
        if (bottom <= height / 2 || bottom + 15 >= height) return;
        AUREA_CHECK(rig.e.set_scene_floor(1, 0, 0, 0, .02f, 1, 0));
        (void)rig.capture(width); // Complete environment/pipeline setup before measuring.

        TextureDesc desc;
        desc.width = width; desc.height = height; desc.format = SurfaceFormat::RGBA16F;
        desc.renderTarget = desc.sampled = desc.transferSrc = true;
        auto target = rig.e.gpu()->create_texture(desc);
        AUREA_CHECK(target.ok()); if (!target.ok()) return;
        auto measure = [&](f32 shift) {
            RenderSettings settings; settings.finalQuality = true; settings.dither = false;
            FrameSnapshot snapshot;
            rig.e.renderer().prepare(*comp, *rig.e.project(), FrameIndex{0}, nullptr, nullptr, nullptr,
                                     settings, 1, 0, DecodeMode::Still, 1, snapshot);
            AUREA_CHECK_EQ(snapshot.scenes.size(), 1u);
            for (auto& scene : snapshot.scenes) for (auto& instance : scene.instances) {
                // Keep the group/floor camera fixed. Only this object's exposure
                // sample changes projection, exactly as a mixed blur on/off group.
                instance.cameraOverride = true;
                instance.sampleView = scene.camera.view;
                instance.sampleCameraPosition = scene.camera.position;
                instance.sampleViewProj = Mat4::translation(Vec3{2 * shift / width, 0, 0})
                    * scene.camera.imageTransform
                    * scene3d::reverse_z_perspective(scene.camera.fovY, f32(width) / height, scene.camera.nearZ)
                    * scene.camera.view;
            }
            OffscreenTarget output{*target, width, height};
            FrameStats stats; RenderTimings timings;
            AUREA_CHECK(rig.e.renderer().render(snapshot, settings, &output, stats, timings).ok());
            rig.e.gpu()->wait_idle();
            std::vector<u16> pixels(usize(width) * height * 4);
            AUREA_CHECK(rig.e.gpu()->read_texture(*target, pixels.data(), width * 8).ok());
            std::array<f64, 4> sums{}; // primary energy/x, reflection energy/x
            for (u32 y = 0; y < height; ++y) for (u32 x = 0; x < width; ++x) {
                const usize index = (usize(y) * width + x) * 4;
                const f64 red = std::max(0.f, half_to_float(pixels[index]) - half_to_float(pixels[index + 1]));
                if (y <= bottom) { sums[0] += red; sums[1] += red * x; }
                else if (y > bottom + 2) { sums[2] += red; sums[3] += red * x; }
            }
            std::printf("    %s shift %.0f: object energy %.3f, reflection energy %.3f\n",
                        unlit ? "unlit" : "emissive PBR", shift, sums[0], sums[2]);
            AUREA_CHECK(sums[0] > 10); AUREA_CHECK(sums[2] > 2);
            return std::array<f64, 4>{sums[1] / std::max(1., sums[0]), sums[3] / std::max(1., sums[2]), sums[0], sums[2]};
        };
        // The rougher case exercises both separable display/HDR reflection
        // filters. A zero-energy reflection must fail before centroid comparison.
        for (const f32 roughness : {.02f, .2f}) {
            AUREA_CHECK(rig.e.set_scene_floor(1, 0, 0, 0, roughness, 1, 0));
            AUREA_CHECK(rig.e.set_scene3d_tonemap(0, 1));
            const auto original = measure(0), shifted = measure(30);
            std::printf("    %s roughness %.2f per-instance camera: object %.2f px, floor reflection %.2f px\n",
                        unlit ? "unlit" : "emissive PBR", roughness, shifted[0] - original[0], shifted[1] - original[1]);
            AUREA_CHECK_NEAR(shifted[0] - original[0], 30, .5);
            AUREA_CHECK_NEAR(shifted[1] - original[1], 30, 1.5);
            AUREA_CHECK(rig.e.set_scene3d_tonemap(0, .25f));
            const auto dimmed = measure(0);
            if (unlit) {
                // Display-linear unlit color bypasses group exposure, including its
                // reflection; folding it into HDR would fail these energy checks.
                AUREA_CHECK_NEAR(dimmed[2] / original[2], 1., .01);
                AUREA_CHECK_NEAR(dimmed[3] / original[3], 1., .01);
            } else {
                AUREA_CHECK(dimmed[2] < original[2] * .6);
                AUREA_CHECK(dimmed[3] < original[3] * .6);
            }
        }
        rig.e.gpu()->destroy_texture(*target);
    }
}

#include "CaptureEpochGpu.inl"
#include "ProxyCaptureGpu.inl"
#include "VulkanDescriptorsGpu.inl"
#include "OpticalFlowSamplingGpu.inl"
#include "FlowCacheSourceGpu.inl"
#include "Heavy3DMotionGpu.inl"
#include "ExternalImportsGpu.inl"
#include "RgbaVideoGpu.inl"
#include "P010VideoGpu.inl"

#include "BoundedCommandsGpu.inl"
#include "DiscardFrameGpu.inl"
#include "FrameGraphLeaseGpu.inl"
#include "ParticleCameraGpu.inl"
#include "SurfaceDeformGpu.inl"
#include "BendGpu.inl"
#include "PageTurnGpu.inl"
#include "MeshWarpGpu.inl"
#include "PaperStationaryGpu.inl"
#include "LightRaysTextGpu.inl"
#include "InterCharBlendGpu.inl"
#include "LightGlowGoldenGpu.inl"
#include "DeepGlowReferenceGpu.inl"
#include "RadialWipeReferenceGpu.inl"
#include "ReferenceBatchAGpu.inl"
#include "ReferenceBatchBGpu.inl"
#include "SapphireOracleGpu.inl"
#include "ExtrudeReferenceGpu.inl"
#include "ReferenceBatchCGpu.inl"
#include "TurbulenceTypesGpu.inl"
#include "Shapes2DGpu.inl"
#include "PrecompTemporalGpu.inl"
#include "aurea/effects/CartoonMotion.hpp"
#include "CartoonMotionGpu.inl"
#include "ReferenceBatchA2Gpu.inl"
#include "UpscaleReferenceGpu.inl"
#include "EffectFailureGpu.inl"
#include "FastBlurReferenceGpu.inl"
#include "MaskBlendGpu.inl"
#include "PuppetGpu.inl"
#include "DeformersGpu.inl"   // 1.2.0 F9: deformadores estilo Live2D
#include "DisintegrateBallsGpu.inl"
#include "Object3DEffectsGpu.inl"
#include "FlowTimeGpu.inl"
#include "FlowQualityGpu.inl"
#include "FlowCost124Gpu.inl"   // 1.2.4 item 9: custo por quadro (AUREA_FLOW_COST=1)
#include "ModelCameraGpu.inl"
#include "RigPoseGpu.inl"
#include "CCEffectsGpu.inl"
#include "SaberLumaDissolveGpu.inl"
#include "MediaCompletionGpu.inl"
#include "DrawingProgressGpu.inl"
#include "SplitParentNullGpu.inl"
#include "GlesFallbackGpu.inl"
#include "AeCompositingGpu.inl"

// -----------------------------------------------------------------------------
// Build 2140: modelos com textura entravam CINZA em aparelho real. O espaço do
// projeto para imagens/modelos (~1/3 do orçamento) apertava o orçamento do
// import inteiro e o pico do decode de cada textura (8 B/pixel) passava do
// teto: toda textura era pulada. Aqui o orçamento é de celular (96 MB) e as
// texturas são 2048² — os 4 formatos precisam mostrar o VERDE da textura.
// -----------------------------------------------------------------------------
namespace {

bool write_green_png(const std::string& path, u32 side) {
    Image8 img;
    img.width = img.height = side;
    img.rgba.resize(static_cast<usize>(side) * side * 4);
    for (usize i = 0; i < img.rgba.size(); i += 4) {
        img.rgba[i] = 0; img.rgba[i + 1] = 255; img.rgba[i + 2] = 0; img.rgba[i + 3] = 255;
    }
    return write_png(path, img);
}

std::string b64_of(const std::vector<u8>& bin) {
    static const char* b64 = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string enc;
    enc.reserve(bin.size() / 3 * 4 + 4);
    for (usize i = 0; i < bin.size(); i += 3) {
        const u32 v = (static_cast<u32>(bin[i]) << 16) | (i + 1 < bin.size() ? static_cast<u32>(bin[i + 1]) << 8 : 0u)
                    | (i + 2 < bin.size() ? bin[i + 2] : 0u);
        enc += b64[(v >> 18) & 63];
        enc += b64[(v >> 12) & 63];
        enc += i + 1 < bin.size() ? b64[(v >> 6) & 63] : '=';
        enc += i + 2 < bin.size() ? b64[v & 63] : '=';
    }
    return enc;
}

/// Quadrado texturizado (unlit) de frente; imagem externa ou embutida (data URI).
std::string write_textured_quad_gltf(const std::string& folder, const std::string& imageUri) {
    const f32 pos[12] = {-0.5f, -0.5f, 0, 0.5f, -0.5f, 0, 0.5f, 0.5f, 0, -0.5f, 0.5f, 0};
    const f32 uv[8] = {0, 1, 1, 1, 1, 0, 0, 0};
    const u16 idx[6] = {0, 1, 2, 0, 2, 3};
    std::vector<u8> bin(48 + 32 + 12);
    std::memcpy(bin.data(), pos, 48);
    std::memcpy(bin.data() + 48, uv, 32);
    std::memcpy(bin.data() + 80, idx, 12);
    const std::string json = std::string(R"({"asset":{"version":"2.0"},"scene":0,"scenes":[{"nodes":[0]}],"nodes":[{"mesh":0}],)")
        + R"("meshes":[{"primitives":[{"attributes":{"POSITION":0,"TEXCOORD_0":1},"indices":2,"material":0}]}],)"
        + R"("materials":[{"pbrMetallicRoughness":{"baseColorTexture":{"index":0},"metallicFactor":0},"extensions":{"KHR_materials_unlit":{}}}],)"
        + R"("extensionsUsed":["KHR_materials_unlit"],"textures":[{"source":0}],"images":[{"uri":")" + imageUri + R"("}],)"
        + R"("buffers":[{"byteLength":92,"uri":"data:application/octet-stream;base64,)" + b64_of(bin) + R"("}],)"
        + R"("bufferViews":[{"buffer":0,"byteOffset":0,"byteLength":48},{"buffer":0,"byteOffset":48,"byteLength":32},{"buffer":0,"byteOffset":80,"byteLength":12}],)"
        + R"("accessors":[{"bufferView":0,"componentType":5126,"count":4,"type":"VEC3","min":[-0.5,-0.5,0],"max":[0.5,0.5,0]},)"
        + R"({"bufferView":1,"componentType":5126,"count":4,"type":"VEC2"},{"bufferView":2,"componentType":5123,"count":6,"type":"SCALAR"}]})";
    const std::string path = folder + (imageUri.rfind("data:", 0) == 0 ? "embutida.gltf" : "externa.gltf");
    std::FILE* f = std::fopen(path.c_str(), "wb");
    if (f) { std::fwrite(json.data(), 1, json.size(), f); std::fclose(f); }
    return path;
}

} // namespace

AUREA_TEST(Gpu, Scene3DTexturedModelsKeepTexturesOnPhoneBudget) {
    AUREA_REQUIRE_GPU();
    namespace fx = aurea::test_fixtures;
    constexpr u32 kSide = 2048;
    const char* names[] = {"glTF embutido", "glTF + PNG externo", "OBJ + MTL + PNG", "FBX + PNG"};
    for (int format = 0; format < 4; ++format) {
        const std::string folder = fx::fresh_model_folder(
            format == 0 ? "aurea_teste_tex_orc_emb" : format == 1 ? "aurea_teste_tex_orc_ext"
            : format == 2 ? "aurea_teste_tex_orc_obj" : "aurea_teste_tex_orc_fbx");
        std::string path;
        if (format == 0) {
            const std::string png = folder + "tmp.png";
            AUREA_CHECK(write_green_png(png, kSide));
            std::vector<u8> bytes;
            if (std::FILE* f = std::fopen(png.c_str(), "rb")) {
                u8 buf[65536];
                for (usize n; (n = std::fread(buf, 1, sizeof buf, f)) > 0;) bytes.insert(bytes.end(), buf, buf + n);
                std::fclose(f);
            }
            std::remove(png.c_str());
            path = write_textured_quad_gltf(folder, "data:image/png;base64," + b64_of(bytes));
        } else if (format == 1) {
            AUREA_CHECK(write_green_png(folder + "verde.png", kSide));
            path = write_textured_quad_gltf(folder, "verde.png");
        } else if (format == 2) {
            path = fx::write_textured_obj(folder);
            fx::write_picked_mtl(folder, "Verde.png");
            AUREA_CHECK(write_green_png(folder + "Verde.png", kSide));
        } else {
            path = fx::write_textured_fbx(folder, "Verde.png");
            AUREA_CHECK(write_green_png(folder + "Verde.png", kSide));
        }
        Engine e;
        EngineConfig ec;
        ec.backend = new vk::Backend();
        ec.backendConfig.enableValidation = false;
        ec.disableAutosave = true;
        ec.workerCount = 2;
        ec.memoryBudgetBytes = 96ull << 20;   // orçamento de celular: ~32 MB para imagens/modelos
        AUREA_CHECK(e.initialize(ec).ok());
        AUREA_CHECK(e.new_project(256, 144, 30.0, nullptr).ok());
        ModelImport mi;
        mi.path = path;
        std::string detail;
        const Result<u64> id = e.import_model(mi, nullptr, &detail);
        AUREA_CHECK_MSG(id.ok(), names[format]);
        if (id.ok()) {
            AUREA_CHECK_MSG(e.model_missing_textures(*id).empty(), names[format]);
            // O estúdio padrão ficou mais claro (357615535, 1.1.4) e o verde lavava no tone map: meia luz mede a textura.
            AUREA_CHECK(e.set_environment_params(0.5f, 0.0f));
            std::vector<u8> rgba;
            u32 w = 0, h = 0;
            AUREA_CHECK(aurea::test::retry_capture([&] { return e.capture_frame_rgba(256, rgba, w, h); }).ok());
            if (w && h && rgba.size() >= static_cast<usize>(w) * h * 4) {
                const u8* c = &rgba[(static_cast<usize>(h / 2) * w + w / 2) * 4];
                std::printf("\n    %s: centro %u,%u,%u (%s)", names[format], c[0], c[1], c[2], detail.c_str());
                // Verde da textura (sem textura: branco/cinza com R alto).
                AUREA_CHECK_MSG(c[1] > 60 && c[0] * 2 < c[1] && c[2] * 2 < c[1], names[format]);
            }
        }
        e.shutdown();
    }
}

#include "V2140RegressionScenarios.inl"
#include "FlowPlaybackGpu.inl"   // Twixtor/Remapear tocando (AUREA_FLOW_PLAY=1 mostra a tabela)
#include "MaterialOverrideGpu.inl"
#include "MorphSharingGpu.inl"
#include "VulkanDispatchOwnersGpu.inl"
#include "SceneTargetGpu.inl"
#include "LightRays3DGpu.inl"
#include "BetaEffects1007Gpu.inl"
#include "ProceduralWipesGpu.inl"
#include "CellAndStarGpu.inl"
#include "DitherGlitchDisplaceGpu.inl"
#include "MinimaxGpu.inl"

#include "RaysFootprintGpu.inl"
#include "SceneWarmupGpu.inl"
#include "VulkanGrowthGpu.inl"
#include "RendererCachesGpu.inl"
#include "VulkanMrtGpu.inl"
#include "Reference3DRegression.inl"
#include "RasterExtrudeGpu.inl"
#include "DepthScene3DGpu.inl"
#include "PreRenderIntegration.inl"
#include "AdjustmentEffectsGpu.inl"
// Copiar fundo (0.3.0): a camada vira janela para as camadas abaixo.
#include "CopyBackgroundGpu.inl"
#include "Effects3DSheetGpu.inl"
#include "MotionTileWallGpu.inl"
#include "ClipMaskGpu.inl"
#include "Scene3DImageBlurGpu.inl"
#include "AmbientOcclusionGpu.inl"
#include "SceneFlareGpu.inl"
#include "Scene3D052Gpu.inl"   // 0.5.2: luz ambiente nos modelos PBR e chão molhado
#include "RayTracingGpu.inl"   // 1.2.0 F2: traçado de raios (beta) por software
#include "RayTracingCostGpu.inl"   // custo por etapa (AUREA_RT_COST=1)
#include "Image3DGpu.inl"
// Aurea PC, Cena 3D: render padrão igual ao de antes + vista, contorno, AE 3D.
#include "Scene3DViewportGpu.inl"

// Correção de cor (0.3.0).
#include "ColorGradeTests.inl"
#include "ConstellationTests.inl"
// Aprimorar e o "Substituir quadros duplicados" do Flow Retime (0.3.0).
#include "EnhanceTests.inl"
// AureaHyper: os caminhos Turbo (0.3.2).
#include "HyperGpu.inl"
// Custo de GPU/CPU de cada efeito do catálogo em 1080p (só imprime).
#include "EffectPerfGpu.inl"
#include "GlitchifyCostGpu.inl"   // custo do Glitchify por etapa (AUREA_GLITCHIFY_COST=1)
#include "EffectLimitsGpu.inl"
// Pedidos de usuários da 0.4.5: Reflexo na água, Envolver com luz, Looks,
// Caneta esferográfica, Poeira e a largura das Persianas.
#include "UserRequests045Gpu.inl"
// Pedidos de usuários da 0.4.5: Tile Shift, Hexagon Tile Rotate/Shift, Hollow
// Box, Time Displacement, o Mirror do Alight Motion e o modo do Desfoque de zoom.
#include "Distort045Gpu.inl"
// Pedidos de usuários da 0.4.5 (glitch): Glitchify completo, Hyper Glitch,
// Block Glitch e Shift Channels.
#include "GlitchPack045Gpu.inl"
// 0.4.5: Remover fundo (sem tela verde) — recorte, controles e export.
#include "BgRemoveGpu.inl"

// 0.4.1 (Reflective Floor): numa camada de ajuste, o que está ACIMA da linha do
// horizonte aparece espelhado no chão, que é opaco abaixo da linha.
AUREA_TEST(EffectPackGpu, ReflectiveFloorMirrorsEverythingBelowTheAdjustmentLayer) {
    AUREA_REQUIRE_GPU();
    Scene s(64, 64);
    s.solid(16, 16, Vec4{1, 1, 1, 1}, 32, 30);                       // objeto claro acima do horizonte (y 22..38; linha em 39,7)
    const LayerId adj = s.solid(8, 8, Vec4{1, 0, 1, 1}, 4, 4);
    s.comp->layer(adj)->adjustment = true;
    auto& fx = s.add_effect(adj, effect_keys::kReflectiveFloor);
    fx.params[4].constant = ParamValue::scalar(0.0f);                // sem distorção
    fx.params[5].constant.v[0] = 0.0f;                               // chão liso
    fx.params[3].constant = ParamValue::scalar(0.0f);                // sem desfoque
    const FloatImage img = s.render();
    const Vec4 refl = img.v(32, 44), floor = img.v(4, 44), above = img.v(32, 30);   // y 44 espelha y 35
    std::printf("\n    reflexo %.3f chao %.3f (alfa %.2f) objeto %.3f ", refl.x, floor.x, floor.w, above.x);
    AUREA_CHECK(above.x > 0.9f);                                     // acima da linha: intacto
    AUREA_CHECK(floor.w > 0.99f);                                    // chão opaco
    AUREA_CHECK(refl.x > floor.x + 0.1f);                            // o objeto refletido no chão
}

// 0.4.1 (Reflective Floor): uma prévia para olhar (só com AUREA_REFLECTIVE_FLOOR_PNG=<arquivo>):
// "letras" claras encostadas no horizonte, chão de ladrilhos gastos com os padrões.
AUREA_TEST(EffectPackGpu, ReflectiveFloorPreviewImage) {
    AUREA_REQUIRE_GPU();
    const char* path = std::getenv("AUREA_REFLECTIVE_FLOOR_PNG");
    if (!path || !*path) return;
    Scene s(640, 360);
    for (int k = 0; k < 6; ++k) s.solid(56, 90, Vec4{0.95f, 0.95f, 0.92f, 1}, 135.0f + 74.0f * static_cast<f32>(k), 172.0f);
    const LayerId adj = s.solid(8, 8, Vec4{1, 0, 1, 1}, 4, 4);
    s.comp->layer(adj)->adjustment = true;
    (void)s.add_effect(adj, effect_keys::kReflectiveFloor);
    const FloatImage img = s.render();
    AUREA_CHECK(write_png(path, img.encoded()));
    // O mesmo chão em 3D (como o + › 3D cria): deitado em X 90°, na linha de 62 %.
    Layer* fl = s.comp->layer(adj);
    fl->threeD = true;
    fl->transform.rotation = Vec3{90.0f, 0.0f, 0.0f};
    fl->transform.position = Vec3{320.0f, 360.0f * 0.62f, 0.0f};
    const FloatImage img3 = s.render();
    AUREA_CHECK(write_png(std::string(path) + ".3d.png", img3.encoded()));
    const Vec4 refl = img3.v(283, 236), between = img3.v(320, 330), above = img3.v(300, 170);
    std::printf("\n    3D: reflexo %.3f entre %.3f objeto %.3f ", refl.x, between.x, above.x);
    AUREA_CHECK(above.x > 0.85f);
    AUREA_CHECK(refl.x > 0.15f);
}

// Relato 0.4.4 ("as cores do efeito Borda não funcionam"): o passe final lia a
// camada com LinearClamp FORA da região dela. Numa imagem de bordas opacas o
// anel saía `m - 1 = 0` e a faixa mostrava os pixels da beirada esticados
// (aqui, verde) em vez da cor escolhida. Só texto (beirada transparente) acertava.
AUREA_TEST(Gpu, BorderOnOpaqueImageUsesTheChosenColor) {
    AUREA_REQUIRE_GPU();
    Scene s(256, 256);
    const LayerId id = s.image(uniform_image(32, 32, 0, 255, 0), 128, 128);   // 112..144
    auto& e = s.add_effect(id, effect_keys::kBorder);
    e.params[0].constant = ParamValue::color(1.0f, 0.0f, 0.0f, 1.0f);   // cor
    e.params[1].constant = ParamValue::scalar(6.0f);                    // largura (px)
    e.params[2].constant = ParamValue::scalar(100.0f);                  // opacidade
    const FloatImage red = s.render();
    const Vec4 band = red.v(147, 128), inside = red.v(128, 128), far = red.v(170, 128);
    std::printf("    borda vermelha: faixa (%.3f %.3f %.3f) dentro (%.3f %.3f %.3f) longe %.3f\n",
                band.x, band.y, band.z, inside.x, inside.y, inside.z, far.x + far.y + far.z);
    AUREA_CHECK(band.x > 0.9f && band.y < 0.05f && band.z < 0.05f);
    AUREA_CHECK(inside.y > 0.9f && inside.x < 0.05f);   // a imagem por dentro fica intacta
    AUREA_CHECK(far.x + far.y + far.z < 0.01f);           // além da largura: fundo
    // Trocar a cor muda a faixa.
    s.comp->layer(id)->effects.back().params[0].constant = ParamValue::color(0.0f, 0.0f, 1.0f, 1.0f);
    const Vec4 blue = s.render().v(147, 128);
    AUREA_CHECK(blue.z > 0.9f && blue.x < 0.05f && blue.y < 0.05f);
}

// Lote "AE 2026": contas dos efeitos novos e consertos dos parciais.
#include "AeEffects2026Gpu.inl"
#include "AeEffects2026MoreGpu.inl"

AUREA_TEST(PsykoColorGpu, OriginalPatternsAnimateAndPreserveTransparency) {
    AUREA_REQUIRE_GPU();
    const auto difference = [](const FloatImage& a, const FloatImage& b) {
        f32 maxRgb = 0.0f, maxAlpha = 0.0f;
        for (usize i = 0; i < a.px.size(); ++i) {
            const f32 delta = std::fabs(a.px[i] - b.px[i]);
            if ((i % 4) == 3) maxAlpha = std::max(maxAlpha, delta);
            else maxRgb = std::max(maxRgb, delta);
        }
        return Vec2{maxRgb, maxAlpha};
    };
    std::array<FloatImage, 2> first;
    const char* keys[] = {"aurea.stylize.psyko_blobs", "aurea.stylize.psyko_stripes"};
    for (usize mode = 0; mode < first.size(); ++mode) {
        Scene s(128, 96);
        s.comp->set_background(Color{0, 0, 0, 0});
        const LayerId layer = s.solid(88, 72, Vec4{0.49f, 0.34f, 0.63f, 0.65f}, 64, 48);
        const FloatImage original = s.render();
        AUREA_CHECK_MSG(gpu().effects.params(effect_type_id(keys[mode])) != nullptr, keys[mode]);
        auto& effect = s.add_effect(layer, keys[mode]);
        first[mode] = s.render();
        const FloatImage later = s.render(FrameIndex{24});
        const auto changed = difference(first[mode], original);
        AUREA_CHECK(changed.x > 0.1f && changed.y < 0.002f);
        AUREA_CHECK(difference(first[mode], later).x > 0.1f);
        const FloatImage seekBack = s.render();
        const auto replay = difference(first[mode], seekBack);
        AUREA_CHECK(replay.x < 0.002f && replay.y < 0.002f);
        effect.params[0].constant = ParamValue::scalar(0.0f);
        const auto bypassed = difference(original, s.render(FrameIndex{24}));
        AUREA_CHECK(bypassed.x < 0.002f && bypassed.y < 0.002f);
    }
    AUREA_CHECK(difference(first[0], first[1]).x > 0.15f);
}

// Pacote "Mar" (0.5.2): oceano, embaixo d'água, cáusticas, onda na praia, ondulação e reflexo.
#include "SeaEffectsGpu.inl"

// 0.5.2: Headbop — golden, export = preview, quadro inteiro e custo do passe.
#include "HeadbopGpu.inl"

// 0.5.2: preenchimento com textura do texto e o efeito Textura.
#include "TextTextureGpu.inl"

// AE layers (2026-11-12): qualidade da camada (Arame/Rascunho) e amostragem bicúbica nos pixels.
#include "AeLayersGpu.inl"

// Rig 2D de rosto: repouso = imagem, olho fechado vira pele, boca abre, pontos no motor.
#include "FaceRigGpu.inl"
namespace {

FloatImage render_with_temporal_neighbors(Scene& scene, FrameIndex frame, bool finalQuality = false) {
    FloatImage image;
    auto& renderer = gpu().renderer;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(6);
    do {
        (void)renderer.take_incomplete();
        image = scene.render(frame, 1, finalQuality);
        if (!renderer.take_incomplete()) return image;
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    } while (std::chrono::steady_clock::now() < deadline);
    AUREA_CHECK_MSG(false, "renderer did not collect all requested temporal frames");
    return image;
}

} // namespace

#include "AureaMoshGpu.inl"
#include "PixelGalaticGpu.inl"
#include "Fx115Gpu.inl"
#include "FxAdjustGpu.inl"
#include "FxBlurGpu.inl"
#include "FxBlur2Gpu.inl"
#include "FxDistortGpu.inl"
#include "FxStylizeGpu.inl"
#include "FxWipeGpu.inl"
#include "FxDissolveGpu.inl"
#include "FxRender1Gpu.inl"
#include "FxMotionTrGpu.inl"
#include "FxStylize3Gpu.inl"
#include "FxStylize4Gpu.inl"
#include "FxCompositeGpu.inl"
#include "FxTimeGpu.inl"
#include "FxLight1Gpu.inl"
#include "FxDissolveGlowGpu.inl"
#include "FxStripGpu.inl"
#include "FxFlutterGpu.inl"
#include "FxWipeNoiseGpu.inl"
#include "FxCloudsGpu.inl"
#include "FxTextureGpu.inl"
#include "FxStylizeSplitGpu.inl"
#include "LiquidGlassGpu.inl"
#include "VectorOracleGpu.inl"
