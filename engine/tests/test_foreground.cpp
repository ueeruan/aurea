#include "TestFramework.hpp"
#include "aurea/Engine.hpp"
#include "aurea/ai/ForegroundEstimator.hpp"
#include "aurea/ai/ForegroundMatte.hpp"
#include "aurea/ai/DepthMapService.hpp"
#include "aurea/ai/RotoService.hpp"
#include "aurea/effects/AreaDeepLight.hpp"
#include "aurea/effects/DepthRelief.hpp"
#include "aurea/scene3d/SceneRenderer.hpp"
#include "aurea/effects/EffectRegistry.hpp"
#include "aurea/project/Presets.hpp"
#include <chrono>
#include <cmath>
#include <thread>
#include <filesystem>
#include "aurea/core/Log.hpp"
#include "SyntheticVideo.hpp"
using namespace aurea;
AUREA_TEST(ForegroundAI, Regression2131ResizeFiltersFineDetailAcrossTheWholeImage) {
    std::vector<u8> image(640*960*4,255), rgb;
    for(u32 y=0;y<960;++y)for(u32 x=0;x<640;++x) {
        auto* p=&image[(y*640+x)*4];p[0]=(x&1)?255:0;p[1]=u8(y*255/959);p[2]=u8(x*255/639);
    }
    ai::foreground_rgb(image.data(),640,960,640*4,4,320,rgb);
    AUREA_CHECK_EQ(rgb.size(),320u*320u*3u);
    for(u32 y=0;y<320;++y)for(u32 x=0;x<320;++x) {
        AUREA_CHECK(std::abs(int(rgb[(y*320+x)*3])-128)<=1);
    }
    AUREA_CHECK(rgb[1]<2);AUREA_CHECK(rgb.back()>253);
    AUREA_CHECK(rgb[(319*320)*3+1]>253);
    AUREA_CHECK(ai::foreground_probability(.002f)<.01f);
    AUREA_CHECK_EQ(ai::foreground_probability(std::numeric_limits<f32>::quiet_NaN()),0.f);
}

AUREA_TEST(ForegroundAI, Regression2131TemporalMaskRejectsFlashesAndSceneCuts) {
    constexpr u32 n=32;
    std::vector<f32> previous(n*n,0),current(n*n,0),next(n*n,0),out;
    std::vector<u8> rgb(n*n*3,20),other;
    for(u32 y=8;y<24;++y)for(u32 x=8;x<24;++x) {
        previous[y*n+x]=next[y*n+x]=.98f;current[y*n+x]=.98f;
        for(u32 c=0;c<3;++c)rgb[(y*n+x)*3+c]=180;
    }
    // One frame loses the lower half of a static subject and spuriously adds a corner.
    for(u32 y=16;y<24;++y)for(u32 x=8;x<24;++x)current[y*n+x]=.01f;
    current[0]=.99f;
    ai::stabilize_foreground(current,rgb,previous,rgb,next,rgb,n,out);
    AUREA_CHECK(out==previous);
    std::vector<f32> reverse;
    ai::stabilize_foreground(current,rgb,next,rgb,previous,rgb,n,reverse);
    AUREA_CHECK(out==reverse);
    // New scene: unrelated neighbours must not restore the old subject.
    other.assign(rgb.size(),255);
    ai::stabilize_foreground(current,rgb,previous,other,next,other,n,out);
    AUREA_CHECK(out==current);
    // A newly exposed background pixel must not inherit foreground coverage.
    other=rgb;for(u32 c=0;c<3;++c)rgb[(16*n+16)*3+c]=20;
    current[16*n+16]=0;
    ai::stabilize_foreground(current,rgb,previous,other,next,other,n,out);
    AUREA_CHECK_EQ(out[16*n+16],0.f);
}
AUREA_TEST(ForegroundAI, RealModelProducesDeterministicFiniteMasks) {
    set_log_sink([](LogLevel,const char* message,void*) {std::printf("\n    %s\n",message);},nullptr);
    ai::ForegroundEstimator model;AUREA_CHECK(model.load().ok());if(!model.loaded())return;
    std::vector<u8> pixels(320*320*4,255);
    for(u32 y=0;y<320;++y)for(u32 x=0;x<320;++x){const bool inside=(int(x)-160)*(int(x)-160)+(int(y)-160)*(int(y)-160)<6400;auto* p=&pixels[(y*320+x)*4];p[0]=inside?220:30;p[1]=inside?40:120;p[2]=inside?30:70;}
    std::vector<f32> first(ai::ForegroundEstimator::kPixels),second(first.size());std::atomic<bool> cancel{false};
    const auto status=model.run(pixels.data(),320,320,1280,4,cancel,first.data());
    std::printf("\n    U2Net status: %u %s\n",static_cast<u32>(status.code()),status.message().data());AUREA_CHECK(status.ok());
    std::printf("\n    U2Net-P CPU: %.1f ms\n",model.last_inference_ms());
    AUREA_CHECK(model.run(pixels.data(),320,320,1280,4,cancel,second.data()).ok());
    AUREA_CHECK(first==second);f32 lo=1,hi=0;for(auto v:first){if(!std::isfinite(v)||v<0||v>1){AUREA_CHECK(false);break;}lo=std::min(lo,v);hi=std::max(hi,v);}
    AUREA_CHECK(hi-lo>.8f);AUREA_CHECK(first[160*320+160]>.5f);AUREA_CHECK(first[0]<.5f);
    cancel=true;AUREA_CHECK_EQ(model.run(pixels.data(),320,320,1280,4,cancel,second.data()).code(),Errc::Cancelled);
    model.unload();AUREA_CHECK(!model.loaded());set_log_sink(nullptr,nullptr);
}

AUREA_TEST(ForegroundAI, AreaDeepLightReusesOriginalImageInEditableLayers) {
    Engine engine;
    EngineConfig config;
    config.workerCount = 1;
    config.disableAutosave = true;
    const auto initialized = engine.initialize(config);
    AUREA_CHECK(initialized.ok());
    if (!initialized.ok()) return;
    AUREA_CHECK(engine.new_project(320, 320, 30, "Area split").ok());
    std::vector<u8> rgba(320u * 320u * 4u, 255);
    for (u32 y = 0; y < 320; ++y) for (u32 x = 0; x < 320; ++x) {
        const auto dx = static_cast<int>(x) - 160, dy = static_cast<int>(y) - 160;
        const bool inside = dx * dx + dy * dy < 6400;
        auto* pixel = rgba.data() + (y * 320 + x) * 4;
        pixel[0] = inside ? 220 : 30;
        pixel[1] = inside ? 40 : 120;
        pixel[2] = inside ? 30 : 70;
    }
    const auto imported = engine.import_image(rgba.data(), 320, 320, "Disc");
    AUREA_CHECK(imported.ok());
    if (!imported.ok()) return;
    const auto sourceId = LayerId::unpack(*imported);
    auto& timeline = engine.project()->timeline();
    const auto parentId = timeline.current();
    const auto before = timeline.composition(parentId)->layer(sourceId)->transform;
    const auto sourceAsset = timeline.composition(parentId)->layer(sourceId)->source;
    const auto response = engine.area_deep_light(*imported, R"({"foregroundOnly":true})");
    json::Value data;
    AUREA_CHECK(json::parse(response, data));
    const auto* ok = data.get("ok");
    if (!ok || !ok->boolean) std::printf("\n    Area Deep Light: %s\n", response.c_str());
    AUREA_CHECK(ok && ok->boolean);
    if (!ok || !ok->boolean) return;
    const auto* groupValue = data.get("layer");
    AUREA_CHECK(groupValue && groupValue->is_number());
    if (!groupValue || !groupValue->is_number()) return;
    const auto groupId = LayerId::unpack(static_cast<u64>(groupValue->number));
    const auto* parent = timeline.composition(parentId);
    const auto* group = parent->layer(groupId);
    AUREA_CHECK(group && group->kind == LayerKind::Composition && group->transform == before);
    AUREA_CHECK(!parent->layer(sourceId)->visible && parent->layer(sourceId)->source == sourceAsset);
    if (!group) return;
    const auto* child = timeline.composition(group->nested.composition);
    AUREA_CHECK(child && child->transparent_background() && child->order().size() == 2);
    if (!child || child->order().size() != 2) return;
    const auto* bg = child->layer(child->order().at(0));
    const auto* fg = child->layer(child->order().at(1));
    AUREA_CHECK(!bg->visible && fg->visible && bg->source == sourceAsset && fg->source == sourceAsset);
    AUREA_CHECK(fg->effects.size() == 2 && bg->effects.size() == 2);
    AUREA_CHECK_EQ(engine.area_deep_light_progress(false), 100);

    // VFX gallery layers share one asset and its exact frame range.
    const auto vfxSource = engine.import_image(rgba.data(), 320, 320, "VFX plate");
    AUREA_CHECK(vfxSource.ok());
    if (!vfxSource.ok()) return;
    auto* vfxPlate = timeline.composition(parentId)->layer(LayerId::unpack(*vfxSource));
    AUREA_CHECK(vfxPlate);
    if (!vfxPlate) return;
    vfxPlate->start = FrameIndex{9};
    vfxPlate->end = FrameIndex{75};
    vfxPlate->offset = FrameIndex{13};
    vfxPlate->speed = 1.5f;
    vfxPlate->reversed = true;
    const Layer timing = *vfxPlate;
    const auto vfxAsset = timing.source;
    const auto gallery = engine.area_deep_light(*vfxSource,
        R"({"passOutput":"passes","passNames":["Plate"],"foregroundOnly":true})");
    json::Value galleryResult;
    AUREA_CHECK(json::parse(gallery, galleryResult));
    const auto* galleryLayer = galleryResult.get("layer");
    AUREA_CHECK(galleryLayer && galleryLayer->is_number());
    if (!galleryLayer || !galleryLayer->is_number()) return;
    const auto galleryId = LayerId::unpack(static_cast<u64>(galleryLayer->number));
    const auto* galleryGroup = timeline.composition(parentId)->layer(galleryId);
    AUREA_CHECK(galleryGroup);
    if (!galleryGroup) return;
    const auto* galleryComp = timeline.composition(galleryGroup->nested.composition);
    AUREA_CHECK(galleryComp && galleryComp->order().size() == 9);
    if (!galleryComp || galleryComp->order().size() != 9) return;
    for (u32 index = 0; index < 9; ++index) {
        const auto* pass = galleryComp->layer(galleryComp->order().at(index));
        AUREA_CHECK(pass && pass->source == vfxAsset);
        if (!pass) return;
        AUREA_CHECK_EQ(pass->duration(), galleryGroup->duration());
        for (const f64 active : {9.0, 17.25, 74.0}) {
            const f64 childTime = galleryGroup->source_frame_f(active);
            AUREA_CHECK_NEAR(pass->source_frame_f(childTime), timing.source_frame_f(active), 1e-9);
        }
        AUREA_CHECK_EQ(pass->visible, index == 8);
        AUREA_CHECK_EQ(pass->muted, index != 8);
        if (index == 0) {
            AUREA_CHECK_EQ(pass->name, std::string{"Plate"});
            AUREA_CHECK(pass->effects.empty());
        } else {
            AUREA_CHECK(!pass->effects.empty());
            if (pass->effects.empty()) return;
            const auto& effect = pass->effects.back();
            AUREA_CHECK_EQ(effect.params[area_light_param::kOutput].constant.v[0],
                static_cast<f32>(index == 8 ? 1 : index + 1));
            AUREA_CHECK_EQ(effect.params[area_light_param::kIntrinsic].constant.as_bool(), index >= 3);
            AUREA_CHECK_EQ(pass->effects.size(), 2u);
            AUREA_CHECK_EQ(pass->effects.front().type, effect_type_id(effect_keys::kRotobrush));
        }
    }

    // A supplied matte is kept on both output and Alfa, even when cutout was requested.
    for (u32 y = 0; y < 320; ++y) for (u32 x = 0; x < 320; ++x) {
        rgba[(y * 320 + x) * 4 + 3] = x < 160 ? u8{0} : u8{192};
    }
    const auto keyed = engine.import_image(rgba.data(), 320, 320, "VFX with alpha");
    AUREA_CHECK(keyed.ok());
    if (!keyed.ok()) return;
    const auto keyedResult = engine.area_deep_light(*keyed, R"({"passOutput":"passes","foregroundOnly":true})");
    json::Value keyedJson;
    AUREA_CHECK(json::parse(keyedResult, keyedJson));
    const auto* keyedLayer = keyedJson.get("layer");
    AUREA_CHECK(keyedLayer && keyedLayer->is_number());
    if (!keyedLayer || !keyedLayer->is_number()) return;
    const auto* keyedGroup = timeline.composition(parentId)->layer(LayerId::unpack(static_cast<u64>(keyedLayer->number)));
    const auto* keyedComp = keyedGroup ? timeline.composition(keyedGroup->nested.composition) : nullptr;
    AUREA_CHECK(keyedComp && keyedComp->order().size() == 9);
    if (!keyedComp || keyedComp->order().size() != 9) return;
    const auto* keyedAlpha = keyedComp->layer(keyedComp->order().at(1));
    const auto* keyedLit = keyedComp->layer(keyedComp->order().at(8));
    AUREA_CHECK(keyedAlpha && keyedAlpha->effects.size() == 1);
    AUREA_CHECK(keyedLit && keyedLit->visible && keyedLit->effects.size() == 1);

    for (usize i = 3; i < rgba.size(); i += 4) rgba[i] = 255;
    const auto cinematic = engine.import_image(rgba.data(), 320, 320, "Cinematic plate with drawn mask");
    AUREA_CHECK(cinematic.ok());
    if (!cinematic.ok()) return;
    auto* cinematicPlate = timeline.composition(parentId)->layer(LayerId::unpack(*cinematic));
    AUREA_CHECK(cinematicPlate);
    if (!cinematicPlate) return;
    Mask drawn;
    drawn.id = cinematicPlate->alloc_mask_id();
    drawn.points = {{{60, 55}}, {{260, 55}}, {{260, 265}}, {{60, 265}}};
    MaskPathKey end;
    end.frame = 20;
    end.points = drawn.points;
    end.points[0].position.x += 15;
    drawn.pathKeys.push_back(end);
    cinematicPlate->masks.push_back(drawn);
    json::Value cinematicJson;
    AUREA_CHECK(json::parse(engine.area_deep_light(*cinematic,
        R"({"passOutput":"passes","cinematic":true,"foregroundOnly":true,
             "stageName":"Editable backdrop","particlesName":"Editable particles","gradeName":"Editable finish"})"),
        cinematicJson));
    const auto* cinematicLayer = cinematicJson.get("layer");
    const auto* cinematicSubject = cinematicJson.get("foreground");
    AUREA_CHECK(cinematicLayer && cinematicSubject && cinematicLayer->is_number() && cinematicSubject->is_number());
    if (!cinematicLayer || !cinematicSubject || !cinematicLayer->is_number() || !cinematicSubject->is_number()) return;
    const auto* cinematicGroup = timeline.composition(parentId)->layer(
        LayerId::unpack(static_cast<u64>(cinematicLayer->number)));
    const auto* cinematicComp = cinematicGroup ? timeline.composition(cinematicGroup->nested.composition) : nullptr;
    AUREA_CHECK(cinematicComp && cinematicComp->order().size() == 12 && cinematicGroup->masks.empty());
    if (!cinematicComp || cinematicComp->order().size() != 12) return;
    AUREA_CHECK_EQ(cinematicComp->fps(), 30.);
    const auto* backdrop = cinematicComp->layer(cinematicComp->order().at(0));
    const auto* particles = cinematicComp->layer(cinematicComp->order().at(9));
    const auto* finish = cinematicComp->layer(cinematicComp->order().at(11));
    const auto* subject = cinematicComp->layer(LayerId::unpack(static_cast<u64>(cinematicSubject->number)));
    AUREA_CHECK(backdrop && backdrop->name == "Editable backdrop" && backdrop->kind == LayerKind::Shape);
    AUREA_CHECK(particles && particles->name == "Editable particles" && particles->kind == LayerKind::ParticleSystem);
    AUREA_CHECK(finish && finish->name == "Editable finish" && finish->kind == LayerKind::Adjustment);
    AUREA_CHECK(subject && subject->visible && subject->effects.size() == 3 && subject->masks.size() == 1);
    const auto* alphaPass = cinematicComp->layer(cinematicComp->order().at(2));
    AUREA_CHECK(alphaPass && alphaPass->masks.size() == 1 && alphaPass->effects.size() == 1);
    if (subject && subject->effects.size() == 3) {
        AUREA_CHECK_EQ(subject->effects[0].type, effect_type_id(effect_keys::kAreaDeepLight));
        AUREA_CHECK_EQ(subject->effects[1].type, effect_type_id("aurea.ai.fog_3d"));
        AUREA_CHECK_EQ(subject->effects[2].type, effect_type_id("aurea.ai.depth_field_reference"));
    }
    if (subject && subject->masks.size() == 1) {
        const auto& preserved = subject->masks.front();
        AUREA_CHECK(preserved.pathKeys.size() == 1);
        if (!preserved.pathKeys.empty())
            AUREA_CHECK_NEAR(preserved.pathKeys.front().points.front().position.x, 75., 1e-6);
    }
    engine.shutdown();
}

AUREA_TEST(ForegroundAI, Regression2131FinalVideoFrameWorksWithoutContainerFrameCount) {
    aurea::test::SyntheticConfig cfg;cfg.width=96;cfg.height=64;cfg.frameCount=2;
    cfg.pattern=aurea::test::SyntheticPattern::MovingSquare;
    aurea::test::SyntheticFactory factory(cfg);
    Asset asset;asset.kind=AssetKind::Video;asset.video.width=96;asset.video.height=64;asset.video.fps=30;
    ai::DepthMapService service(true);
    const auto last=service.video(1001,&factory,asset,101,33333,33333,true);
    AUREA_CHECK(last);if(!last)return;
    AUREA_CHECK_EQ(last->disparity.size(),ai::ForegroundEstimator::kPixels);
    service.clear();
    const auto reversed=service.video(1001,&factory,asset,101,33333,33333,true);
    AUREA_CHECK(reversed);if(reversed)AUREA_CHECK(reversed->disparity==last->disparity);
}

// =============================================================================
//  Bugs 0.3.4: "Rotobrush não inicia, mesmo depois de seguir o aviso 'a
//  propagação falhou'". Um decoder que deu erro (codec do aparelho tomado, estado
//  de erro do MediaCodec) era reaproveitado para sempre pelo DepthMapService: toda
//  tentativa seguinte falhava e "pinte mais um traço ou propague de novo" nunca
//  funcionava. Agora o decoder com erro sai, o próximo pedido abre outro, e o
//  status diz o motivo (3 = leitura do vídeo).
// =============================================================================
namespace {
/// Decoder do aparelho em estado de erro: seek "funciona", nenhum quadro sai.
class DeadDecoder final : public VideoDecoderBackend {
public:
    explicit DeadDecoder(const VideoStreamInfo& info) : info_(info) {}
    const VideoStreamInfo& info() const noexcept override { return info_; }
    Status seek_to_keyframe(i64) noexcept override { return OkStatus; }
    Status next_frame(i64, FrameRef&, i64&, bool& eos) noexcept override {
        eos = false;
        return Status{Errc::DecodeFailed, "codec em estado de erro"};
    }
private:
    VideoStreamInfo info_;
};

/// Abre decoders mortos enquanto `dead` > 0 (cada abertura gasta um), depois sintéticos.
class FlakyFactory final : public VideoSourceFactory {
public:
    explicit FlakyFactory(const aurea::test::SyntheticConfig& c) : inner_(c) {}
    bool probe(const char* path, MediaProbe& out) override { return inner_.probe(path, out); }
    std::unique_ptr<VideoDecoderBackend> open_video(const Asset& asset, MediaPriority priority) override {
        ++opened;
        if (dead.load() > 0) {
            dead.fetch_sub(1);
            aurea::test::SyntheticDecoder probe(cfg());
            return std::make_unique<DeadDecoder>(probe.info());
        }
        return inner_.open_video(asset, priority);
    }
    std::atomic<i32> dead{0};
    std::atomic<u32> opened{0};
private:
    aurea::test::SyntheticConfig cfg() const {
        aurea::test::SyntheticConfig c; c.width = 96; c.height = 64; c.frameCount = 6;
        c.pattern = aurea::test::SyntheticPattern::MovingSquare;
        return c;
    }
    aurea::test::SyntheticFactory inner_;
};

aurea::test::SyntheticConfig flaky_config() {
    aurea::test::SyntheticConfig c; c.width = 96; c.height = 64; c.frameCount = 6;
    c.pattern = aurea::test::SyntheticPattern::MovingSquare;
    return c;
}

Asset flaky_asset() {
    Asset a; a.kind = AssetKind::Video; a.video.width = 96; a.video.height = 64; a.video.fps = 30;
    a.video.frameCount.value = 6;
    return a;
}

bool wait_roto_idle(const ai::RotoService& roto, u32 ms) {
    const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
    while (std::chrono::steady_clock::now() < until) {
        if (!roto.progress().running) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    return false;
}
} // namespace

AUREA_TEST(ForegroundAI, Bugs034DecoderInErrorIsReopenedOnTheNextRequest) {
    FlakyFactory factory(flaky_config());
    factory.dead = 1;
    const Asset asset = flaky_asset();
    ai::DepthMapService service(true);
    // 1º pedido: o decoder aberto está morto — falha, com o motivo "leitura".
    const auto first = service.foreground_video_frame(&factory, asset, 0xAB, 0, 30.0);
    AUREA_CHECK(!first);
    AUREA_CHECK_EQ(service.last_failure(), static_cast<u32>(ai::DepthMapService::kFailDecode));
    // 2º pedido (o usuário seguiu o aviso): antes reaproveitava o morto e falhava
    // para sempre; agora abre outro decoder e o mapa sai.
    const auto second = service.foreground_video_frame(&factory, asset, 0xAB, 0, 30.0);
    AUREA_CHECK(second);
    AUREA_CHECK_EQ(factory.opened.load(), 2u);
    if (second) AUREA_CHECK_EQ(second->disparity.size(), ai::ForegroundEstimator::kPixels);
}

AUREA_TEST(ForegroundAI, Bugs034FailedPropagationReportsTheReasonAndPropagatingAgainWorks) {
    FlakyFactory factory(flaky_config());
    factory.dead = 1000;   // toda abertura morta até o "aparelho" liberar o codec
    const Asset asset = flaky_asset();
    ai::DepthMapService fg(true);
    ai::RotoService roto;
    ai::RotoService::Source src;
    src.fg = &fg; src.factory = &factory; src.asset = asset; src.sourceKey = 0xCD;
    src.fps = 30.0; src.frameCount = 6; src.layerW = 96; src.layerH = 64;
    ai::RotoStroke s; s.frame = 0; s.radius = 0.1f; s.points = {Vec2{0.5f, 0.5f}};
    const ai::RotoStrokes strokes{s};
    roto.propagate(77, strokes, src, 0, 2);
    AUREA_CHECK(wait_roto_idle(roto, 20'000));
    const auto failed = roto.progress();
    AUREA_CHECK(failed.failed);
    AUREA_CHECK_EQ(failed.reason, static_cast<u32>(ai::DepthMapService::kFailDecode));
    // O codec volta; "Propagar clipe" de novo funciona e o motivo some.
    factory.dead = 0;
    fg.retry_failed();
    roto.propagate(77, strokes, src, 0, 2);
    AUREA_CHECK(wait_roto_idle(roto, 60'000));
    const auto again = roto.progress();
    AUREA_CHECK(!again.failed);
    AUREA_CHECK_EQ(again.reason, 0u);
    AUREA_CHECK_EQ(again.done, i64{3});
    AUREA_CHECK(roto.ready(77, strokes, 2, 0));
}

// 1.1.6 Cena 3D: a profundidade do vídeo usa a mesma mediana no tempo, com os
// vizinhos levados à escala do quadro atual (a disparidade da rede é relativa).
AUREA_TEST(ForegroundAI, VideoDepthFlickerIsRemovedEvenWhenNeighboursChangeScale) {
    constexpr u32 n=32;
    std::vector<f32> previous(n*n),current(n*n),next(n*n),out;
    std::vector<u8> rgb(n*n*3,90);
    for(u32 i=0;i<n*n;++i){const f32 d=(i%n)/f32(n);current[i]=d;previous[i]=d*2.f+1.f;next[i]=d*.5f-3.f;}
    current[5*n+20]=.9f;   // um pixel que pisca só neste quadro
    ai::stabilize_depth(current,rgb,0.f,1.f,previous,rgb,1.f,3.f,next,rgb,-3.f,-2.5f,n,out);
    AUREA_CHECK_NEAR(out[5*n+20],20.f/n,1e-4f);
    AUREA_CHECK_NEAR(out[7*n+9],9.f/n,1e-4f);
    // Corte de cena: vizinhos de outra imagem não entram.
    std::vector<u8> other(rgb.size(),250);
    ai::stabilize_depth(current,rgb,0.f,1.f,previous,other,1.f,3.f,next,other,-3.f,-2.5f,n,out);
    AUREA_CHECK_NEAR(out[5*n+20],.9f,1e-6f);
}

// Cena 3D: a luz vai para a lâmpada/janela da foto, não para um ponto fixo.
AUREA_TEST(ForegroundAI, DepthSceneFindsTheLightInThePhoto) {
    constexpr u32 w = 320, h = 180;
    std::vector<u8> rgba(w * h * 4u, 255);
    const auto paint = [&](f32 cx, f32 cy) {
        for (u32 y = 0; y < h; ++y) for (u32 x = 0; x < w; ++x) {
            u8* p = &rgba[(static_cast<usize>(y) * w + x) * 4];
            const f32 dx = (x + 0.5f) / w - cx, dy = ((y + 0.5f) / h - cy) * h / w;
            const bool lamp = dx * dx + dy * dy < 0.004f;
            p[0] = lamp ? 255 : 30; p[1] = lamp ? 236 : 34; p[2] = lamp ? 200 : 40;
        }
    };
    paint(0.78f, 0.62f);
    Vec2 at{};
    AUREA_CHECK(depth_relief::find_light(rgba.data(), w, h, at));
    AUREA_CHECK(std::fabs(at.x - 0.78f) < 0.05f && std::fabs(at.y - 0.62f) < 0.07f);
    // Escura de ponta a ponta: sem luz achada (fica a do efeito).
    for (usize i = 0; i < rgba.size(); i += 4) { rgba[i] = rgba[i + 1] = rgba[i + 2] = 40; }
    AUREA_CHECK(!depth_relief::find_light(rgba.data(), w, h, at));

    Engine engine;
    EngineConfig config;
    config.workerCount = 1;
    config.disableAutosave = true;
    if (!engine.initialize(config).ok()) { AUREA_CHECK(false); return; }
    AUREA_CHECK(engine.new_project(w, h, 30, "Luz").ok());
    paint(0.2f, 0.25f);
    const auto imported = engine.import_image(rgba.data(), w, h, "Foto");
    AUREA_CHECK(imported.ok());
    if (!imported.ok()) return;
    const auto response = engine.depth_scene(*imported, R"({"move":"none","separate":false,"sweep":false})");
    AUREA_CHECK(response.find("\"ok\":true") != std::string::npos);
    auto& timeline = engine.project()->timeline();
    const Layer* bg = timeline.composition(timeline.current())->layer(LayerId::unpack(*imported));
    AUREA_CHECK(bg && !bg->effects.empty() && bg->effects[0].type == effect_type_id(effect_keys::kDepthLight));
    if (!bg || bg->effects.empty()) return;
    const ParamValue& light = bg->effects[0].params[1].constant;   // "light"
    std::printf("    luz %.2f,%.2f ", light.v[0], light.v[1]);
    AUREA_CHECK(std::fabs(light.v[0] - 0.2f) < 0.05f && std::fabs(light.v[1] - 0.25f) < 0.07f);
}

// 1.1.6 "Cena 3D (IA)": um toque monta relevo + sujeito + câmera + luz.
AUREA_TEST(ForegroundAI, DepthSceneBuildsEditableLayersInOneStep) {
    Engine engine;
    EngineConfig config;
    config.workerCount = 1;
    config.disableAutosave = true;
    const auto initialized = engine.initialize(config);
    AUREA_CHECK(initialized.ok());
    if (!initialized.ok()) return;
    AUREA_CHECK(engine.new_project(640, 360, 30, "Cena 3D").ok());
    std::vector<u8> rgba(640u * 360u * 4u, 255);
    for (u32 i = 0; i < 640u * 360u; ++i) { rgba[i * 4] = 40; rgba[i * 4 + 1] = 90; rgba[i * 4 + 2] = 160; }
    const auto imported = engine.import_image(rgba.data(), 640, 360, "Foto");
    AUREA_CHECK(imported.ok());
    if (!imported.ok()) return;
    auto& timeline = engine.project()->timeline();
    const auto* comp = timeline.composition(timeline.current());
    const u32 before = comp->order().size();
    const f32 scaleBefore = comp->layer(LayerId::unpack(*imported))->transform.scale.x;

    // Pedidos inválidos não mexem em nada.
    AUREA_CHECK(engine.depth_scene(*imported, R"({"move":"voar"})").find("\"ok\":false") != std::string::npos);
    AUREA_CHECK(engine.depth_scene(0, "{}").find("\"ok\":false") != std::string::npos);
    AUREA_CHECK_EQ(comp->order().size(), before);

    const auto response = engine.depth_scene(*imported, R"({"move":"orbit","separate":true,"light":true})");
    json::Value data;
    AUREA_CHECK(json::parse(response, data));
    const auto* ok = data.get("ok");
    if (!ok || !ok->boolean) std::printf("\n    Cena 3D: %s\n", response.c_str());
    AUREA_CHECK(ok && ok->boolean);
    if (!ok || !ok->boolean) return;
    comp = timeline.composition(timeline.current());
    AUREA_CHECK_EQ(comp->order().size(), before + 2);   // sujeito + câmera
    const Layer* bg = comp->layer(LayerId::unpack(*imported));
    AUREA_CHECK(bg && bg->threeD);
    if (!bg) return;
    AUREA_CHECK(bg->transform.scale.x > scaleBefore * 1.01f);   // margem para a câmera andar
    // A luz entra antes do relevo (o relevo lê a imagem pronta).
    AUREA_CHECK(bg->effects.size() == 2 &&
                bg->effects[0].type == effect_type_id(effect_keys::kDepthLight) &&
                bg->effects[1].type == effect_type_id(effect_keys::kDepthRelief));
    const auto* subjectValue = data.get("subject");
    AUREA_CHECK(subjectValue && subjectValue->is_number() && subjectValue->number > 0);
    if (!subjectValue || !subjectValue->is_number()) return;
    const Layer* subject = comp->layer(LayerId::unpack(static_cast<u64>(subjectValue->number)));
    AUREA_CHECK(subject && subject->threeD && subject->muted && subject->source == bg->source);
    if (!subject) return;
    AUREA_CHECK(comp->z_index_of(LayerId::unpack(static_cast<u64>(subjectValue->number))) > comp->z_index_of(LayerId::unpack(*imported)));
    // A mesma luz do fundo bate no sujeito, antes do recorte (ela lê a imagem
    // inteira, com a lâmpada); depois o recorte e o relevo.
    AUREA_CHECK(subject->effects.size() == 3 &&
                subject->effects[0].type == effect_type_id(effect_keys::kDepthLight) &&
                subject->effects[1].type == effect_type_id(effect_keys::kBackgroundRemove) &&
                subject->effects[2].type == effect_type_id(effect_keys::kDepthRelief));
    AUREA_CHECK(subject->transform.position.z < bg->transform.position.z);
    const auto* cameraValue = data.get("camera");
    AUREA_CHECK(cameraValue && cameraValue->is_number() && cameraValue->number > 0);
    if (!cameraValue || !cameraValue->is_number()) return;
    const Layer* cam = comp->layer(LayerId::unpack(static_cast<u64>(cameraValue->number)));
    AUREA_CHECK(cam && cam->kind == LayerKind::Camera && cam->camera.active);
    if (!cam) return;
    const Track* px = cam->tracks.find(TrackProperty::PositionX);
    const Track* ry = cam->tracks.find(TrackProperty::RotationY);
    AUREA_CHECK(px && px->keys.size() == 2 && px->keys.front().value < px->keys.back().value);
    AUREA_CHECK(ry && ry->keys.size() == 2 && ry->keys.front().value > 0 && ry->keys.back().value < 0);
    // Lente: foco no sujeito (mais perto que o plano da camada), fundo desfocado.
    AUREA_CHECK(cam->camera.dofEnabled);
    AUREA_CHECK(cam->camera.focusDistance > 1.0f && cam->camera.focusDistance < -scene3d::default_camera(640, 360).position.z);
    // Com o sujeito por cima, o fundo não rasga (sem degraus em volta do cabelo).
    AUREA_CHECK(bg->effects[1].params.size() > depth_relief::kTear &&
                bg->effects[1].params[depth_relief::kTear].constant.as_float() == 0.0f);
    // A luz atravessa a cena com keyframes de verdade (Posição da luz x, y e
    // a distância), no fundo e no sujeito (a cópia leva os mesmos keyframes).
    for (const Layer* l : {bg, subject}) {
        const u32 fx = l->effects[0].id;
        const Track* lx = l->tracks.find(TrackProperty::EffectParam, fx, param_track_key(1, 0));
        const Track* ly = l->tracks.find(TrackProperty::EffectParam, fx, param_track_key(1, 1));
        const Track* lz = l->tracks.find(TrackProperty::EffectParam, fx, param_track_key(2, 0));
        AUREA_CHECK(lx && ly && lz && lx->keys.size() == 5 && ly->keys.size() == 5 && lz->keys.size() == 5);
        if (lx && lx->keys.size() == 5) AUREA_CHECK(lx->keys.front().value < 0.2f && lx->keys.back().value > 0.8f);
        if (ly && ly->keys.size() == 5) AUREA_CHECK(ly->keys[2].value < ly->keys.front().value);   // sobe no meio
    }

    // Duas vezes na mesma camada: avisa, não empilha.
    AUREA_CHECK(engine.depth_scene(*imported, "{}").find("\"exists\"") != std::string::npos);
    // Com câmera na cena, ela é mantida (não cria outra).
    const auto second = engine.import_image(rgba.data(), 640, 360, "Outra");
    AUREA_CHECK(second.ok());
    if (!second.ok()) return;
    const u32 count = timeline.composition(timeline.current())->order().size();
    const auto kept = engine.depth_scene(*second, R"({"move":"dolly","separate":false,"light":false})");
    AUREA_CHECK(kept.find("\"cameraKept\":true") != std::string::npos);
    AUREA_CHECK_EQ(timeline.composition(timeline.current())->order().size(), count);

    // Estilo "Feixes e névoa": a luz volumétrica, com a contraluz só no sujeito
    // (no fundo ela virava um fantasma na órbita).
    const auto third = engine.import_image(rgba.data(), 640, 360, "Feixes");
    AUREA_CHECK(third.ok());
    if (!third.ok()) return;
    const auto beams = engine.depth_scene(*third, R"({"move":"orbit","separate":true,"lightStyle":"volumetric"})");
    json::Value bdata;
    AUREA_CHECK(json::parse(beams, bdata) && bdata.get("ok") && bdata.get("ok")->boolean);
    AUREA_CHECK(beams.find("\"lightStyle\":\"volumetric\"") != std::string::npos);
    const auto* bsubject = bdata.get("subject");
    if (!bsubject || !bsubject->is_number()) { AUREA_CHECK(false); return; }
    comp = timeline.composition(timeline.current());
    const Layer* vbg = comp->layer(LayerId::unpack(*third));
    const Layer* vsub = comp->layer(LayerId::unpack(static_cast<u64>(bsubject->number)));
    AUREA_CHECK(vbg && vsub && vbg->effects[0].type == effect_type_id(effect_keys::kVolumetricLight) &&
                vsub->effects[0].type == effect_type_id(effect_keys::kVolumetricLight));
    if (!vbg || !vsub) return;
    AUREA_CHECK(vbg->effects[0].params.size() > 20 && vbg->effects[0].params[20].constant.as_float() < 0.01f);
    AUREA_CHECK(vsub->effects[0].params.size() > 20 && vsub->effects[0].params[20].constant.as_float() > 0.99f);
}
