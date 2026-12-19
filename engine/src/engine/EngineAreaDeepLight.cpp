#include "aurea/Engine.hpp"

#include "aurea/ai/DepthMapService.hpp"
#include "aurea/ai/RotoMatte.hpp"
#include "aurea/effects/AreaDeepLight.hpp"
#include "aurea/effects/EffectRegistry.hpp"
#include "aurea/effects/Particular.hpp"
#include "aurea/export/ImageEncode.hpp"
#include "aurea/media/ImageSequence.hpp"
#include "aurea/project/FileIO.hpp"
#include "aurea/project/MediaStorage.hpp"
#include "aurea/project/Presets.hpp"
#include "aurea/render/Renderer.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <initializer_list>
#include <limits>
#include <thread>

namespace aurea {
namespace {

using Clock = std::chrono::steady_clock;

std::string area_error(const char* code, const char* message) {
    json::Writer w;
    return w.begin_object().key("ok").value(false).key("error").value(std::string(code))
        .key("message").value(std::string(message)).end_object().str();
}

std::string area_title(const json::Value* value, const char* fallback) {
    if (value && value->is_string() && !value->string.empty() && value->string.size() <= 120 &&
        std::none_of(value->string.begin(), value->string.end(), [](char c) {
            return static_cast<unsigned char>(c) < 0x20;
        })) return value->string;
    return fallback;
}

u32 add_area_effect(Layer& layer, EffectTypeId type, const ParameterRegistry& params) {
    EffectInstance effect;
    effect.id = layer.alloc_effect_id();
    effect.type = type;
    initialize_instance(effect, params);
    const u32 id = effect.id;
    layer.effects.push_back(std::move(effect));
    return id;
}

Layer area_media(const Layer& source, std::string name) {
    Layer part;
    part.kind = source.kind;
    part.name = std::move(name);
    part.source = source.source;
    part.start = source.offset;
    part.end = FrameIndex{source.offset.value + source.duration().value};
    part.offset = source.offset;
    part.speed = source.speed;
    part.reversed = source.reversed;
    part.loopMedia = source.loopMedia;
    part.timeRemap = source.timeRemap;
    part.timeRemapEnabled = source.timeRemapEnabled;
    part.keepPitch = source.keepPitch;
    part.frameBlend = source.frameBlend;
    part.vectorBlur = source.vectorBlur;
    part.muted = source.muted || source.audioUnlinked;
    part.audioUnlinked = source.audioUnlinked;
    if (const auto* speed = source.speed_track()) part.tracks.add(*speed);
    return part;
}

bool has_independent_matte(const Layer& layer) {
    const auto active = [](const Mask& mask) { return mask.operation != MaskOperation::None; };
    return std::any_of(layer.masks.begin(), layer.masks.end(), [&](const Mask& mask) {
        return active(mask) && mask.closed &&
            (mask.points.size() >= 3 || (!mask.pathKeys.empty() && mask.pathKeys.front().points.size() >= 3));
    }) && std::none_of(layer.masks.begin(), layer.masks.end(), [&](const Mask& mask) {
        return active(mask) && (!mask.drivers.empty() || (mask.pathExpression && mask.pathExpressionEnabled));
    });
}

void copy_area_matte(Layer& part, const Layer& source) {
    part.masks = source.masks;
    part.nextMaskId = source.nextMaskId;
    for (u32 index = 0; index < source.tracks.size(); ++index) {
        const auto& track = source.tracks.at(index);
        if (track.property == TrackProperty::MaskParam) part.tracks.add(track);
    }
}

u32 area_mask(Layer& part, const ParameterRegistry& roto, u32 split) {
    const u32 id = add_area_effect(part, effect_type_id(effect_keys::kRotobrush), roto);
    part.effects.back().params[ai::kRotoAreaSplitParam].constant = ParamValue::scalar(static_cast<f32>(split));
    return id;
}

u32 area_light(Layer& part, const ParameterRegistry& light, AreaLightOutput output, bool intrinsic = false) {
    const u32 id = add_area_effect(part, effect_type_id(effect_keys::kAreaDeepLight), light);
    auto& params = part.effects.back().params;
    params[area_light_param::kOutput].constant = ParamValue::scalar(static_cast<f32>(output));
    params[11].constant = ParamValue::boolean(true);
    if (intrinsic) params[area_light_param::kIntrinsic].constant = ParamValue::boolean(true);
    return id;
}

using AreaEffectValues = std::initializer_list<std::pair<const char*, ParamValue>>;

bool set_area_effect_values(EffectInstance& effect, const ParameterRegistry& parameters,
                            AreaEffectValues values) {
    for (const auto& [name, value] : values) {
        const u32 index = parameters.find(name);
        if (index >= effect.params.size()) return false;
        effect.params[index].constant = value;
    }
    return true;
}

bool add_area_effect_values(Layer& layer, const EffectRegistry& effects, const char* key,
                            AreaEffectValues values) {
    const auto type = effect_type_id(key);
    const auto* parameters = effects.params(type);
    if (!parameters) return false;
    add_area_effect(layer, type, *parameters);
    return set_area_effect_values(layer.effects.back(), *parameters, values);
}

bool cinematic_light(Layer& subject, const EffectRegistry& effects, const ParameterRegistry& lighting) {
    const auto number = ParamValue::scalar;
    const auto color = ParamValue::color;
    if (!set_area_effect_values(subject.effects.back(), lighting, {
            {"mix", number(72.f)}, {"intensity", number(41.f)}, {"light_type", number(1.f)},
            {"azimuth", number(-35.f)}, {"elevation", number(55.f)}, {"light_distance", number(1.45f)},
            {"softness", number(89.f)}, {"fill", number(51.f)},
            {"fill_color", color(.72f, .82f, 1.f, 1.f)}, {"roughness", number(72.f)},
            {"specular", number(28.f)}, {"delight", number(39.f)},
            {"rim_intensity", number(70.f)}, {"rim_azimuth", number(-20.f)}, {"rim_elevation", number(18.f)},
            {"rim_softness", number(30.f)}, {"rim_color", color(.95f, .93f, 1.f, 1.f)},
            {"side_intensity", number(56.f)}, {"side_azimuth", number(90.f)}, {"side_elevation", number(24.f)},
            {"side_softness", number(62.f)}, {"side_color", color(.36f, .67f, 1.f, 1.f)},
        })) return false;
    return add_area_effect_values(subject, effects, "aurea.ai.fog_3d", {
               {"fog_color", color(.29f, .39f, .55f, 1.f)}, {"opacity", number(13.f)},
               {"start_depth", number(30.f)}, {"end_depth", number(100.f)},
               {"scattering_density", number(19.f)}, {"foggy_background", ParamValue::boolean(false)},
           }) &&
           add_area_effect_values(subject, effects, "aurea.ai.depth_field_reference", {
               {"focal_plane", number(170.f)}, {"focal_thickness", number(390.f)},
               {"max_radius", number(3.f)},
           });
}

void cinematic_time(Layer& layer, const Layer& source) {
    layer.start = source.offset;
    layer.end = FrameIndex{source.offset.value + source.duration().value};
}

bool cinematic_stage(Composition& child, const Layer& source, const json::Value& options) {
    auto* stage = child.layer(child.add_layer(LayerKind::Shape, area_title(options.get("stageName"), "Fundo da cena")));
    if (!stage) return false;
    cinematic_time(*stage, source);
    const auto w = static_cast<f32>(child.width());
    const auto h = static_cast<f32>(child.height());
    stage->shape.bounds = Rect{0.f, 0.f, w, h};
    stage->transform.anchor = stage->transform.position = Vec3{w * .5f, h * .5f, 0.f};
    stage->shape.fillKind = 1;
    stage->shape.gradType = 1;
    stage->shape.gradStart = Vec2{.40f, .25f};
    stage->shape.gradEnd = Vec2{.86f, .94f};
    stage->shape.gradColor0 = Vec4{.22f, .29f, .41f, 1.f};
    stage->shape.gradColor1 = Vec4{.029f, .036f, .062f, 1.f};
    return true;
}

bool cinematic_particles(Composition& child, const Layer& source, const json::Value& options,
                         const EffectRegistry& effects) {
    auto* layer = child.layer(child.add_layer(LayerKind::ParticleSystem,
        area_title(options.get("particlesName"), "Partículas suspensas")));
    if (!layer) return false;
    cinematic_time(*layer, source);
    const auto w = static_cast<f32>(child.width());
    const auto h = static_cast<f32>(child.height());
    layer->transform.anchor = Vec3{w * .5f, h * .5f, 0.f};
    layer->transform.position = Vec3{w * .50f, h * .43f, 0.f};
    layer->blendMode = BlendMode::Add;
    layer->particles.emitterType = static_cast<u32>(ParticleEmitter::Particular);
    const auto type = effect_type_id(effect_keys::kParticular);
    const auto* parameters = effects.params(type);
    if (!parameters || parameters->count() < particular::kParamCount) return false;
    add_area_effect(*layer, type, *parameters);
    auto& effect = layer->effects.back();
    if (!particular::apply_preset(effect, *parameters, 6)) return false;
    const auto set = [&](particular::Param parameter, f32 value) {
        effect.params[parameter].constant = ParamValue::scalar(value);
    };
    using namespace particular;
    set(kRate, 7.f);
    set(kPreRoll, 3800.f);
    set(kEmitterW, 85.f);
    set(kEmitterH, 56.f);
    set(kEmitterD, 32.f);
    set(kLife, 4000.f);
    set(kLifeRandom, 30.f);
    set(kFeather, 90.f);
    set(kSize, 3.2f * h / 1080.f);
    set(kSizeRandom, 78.f);
    set(kOpacity, 21.f);
    set(kVelocity, 6.f);
    set(kGravity, 0.f);
    set(kWindY, -1.5f);
    set(kAirDrag, 63.f);
    set(kShape, static_cast<f32>(kShapeFadedSphere));
    effect.params[kColor].constant = ParamValue::color(.80f, .86f, 1.f, 1.f);
    effect.params[kColorEnd].constant = ParamValue::color(.52f, .58f, .77f, 1.f);
    return true;
}

bool cinematic_grade(Composition& child, const Layer& source, const json::Value& options,
                     const EffectRegistry& effects) {
    auto* grade = child.layer(child.add_layer(LayerKind::Adjustment,
        area_title(options.get("gradeName"), "Acabamento de cor")));
    if (!grade) return false;
    cinematic_time(*grade, source);
    const auto number = ParamValue::scalar;
    return add_area_effect_values(*grade, effects, effect_keys::kColorGrade, {
        {"contrast", number(7.f)}, {"highlights", number(-5.f)}, {"vibrance", number(6.f)},
    });
}

Layer area_part(const Layer& source, std::string name, bool subject, bool hideBackground,
                const ParameterRegistry& roto, const ParameterRegistry& light, bool still) {
    Layer part = area_media(source, std::move(name));
    part.visible = subject || !hideBackground;
    part.muted = !subject || part.muted;
    area_mask(part, roto, subject ? ai::kRotoAreaSplitSubject : ai::kRotoAreaSplitBackground);
    add_area_effect(part, effect_type_id(effect_keys::kAreaDeepLight), light);
    auto& lighting = part.effects.back();
    lighting.params[1].constant = ParamValue::scalar(subject ? 70.0f : 28.0f);
    lighting.params[11].constant = ParamValue::scalar(still ? 1.0f : 0.0f);
    return part;
}

} // namespace

int Engine::area_deep_light_progress(bool cancel) noexcept {
    if (cancel) areaDeepLightCancelled_.store(true, std::memory_order_release);
    return areaDeepLightProgress_.load(std::memory_order_relaxed);
}

std::string Engine::area_deep_light(u64 sourceLayer, const std::string& requestJson) noexcept try {
    std::unique_lock active(areaDeepLightMutex_, std::try_to_lock);
    if (!active.owns_lock()) return area_error("busy", "Uma análise já está em andamento.");
    areaDeepLightCancelled_.store(false, std::memory_order_release);
    areaDeepLightProgress_.store(0, std::memory_order_relaxed);
    struct ResetProgress {
        std::atomic<int>& progress;
        ~ResetProgress() {
            if (progress.load(std::memory_order_relaxed) != 100) progress.store(-1, std::memory_order_relaxed);
        }
    } resetProgress{areaDeepLightProgress_};
    const auto cancelled = [&] { return areaDeepLightCancelled_.load(std::memory_order_acquire); };
    const bool scene = sourceLayer == 0;
    const LayerId sourceId = LayerId::unpack(sourceLayer);
    json::Value options;
    if (requestJson.size() > 4096 || !json::parse(requestJson.empty() ? "{}" : requestJson, options) || !options.is_object())
        return area_error("request", "Pedido de análise inválido.");
    const auto* passOutput = options.get("passOutput");
    const bool passes = passOutput && passOutput->is_string() && passOutput->string == "passes";
    const bool pbr = passOutput && passOutput->is_string() && passOutput->string == "relight";
    if (passOutput && !passes && !pbr) return area_error("request", "Modo de análise inválido.");
    const auto* style = options.get("cinematic");
    const bool cinematic = style && style->type == json::Value::Type::Bool && style->boolean;
    if (cinematic && (!passes || scene)) return area_error("source", "Selecione uma imagem ou vídeo para a cena de luz.");
    const auto title = area_title(options.get("groupName"), cinematic ? "Cena de luz" : passes ? "Passes VFX" : "Area Deep Light");
    const auto subjectName = area_title(options.get("foregroundName"), "Primeiro plano");
    const auto backgroundName = area_title(options.get("backgroundName"), "Fundo");
    const auto relightName = area_title(options.get("relightName"), passes ? "Luz 3D" : title.c_str());
    const auto* hide = options.get("foregroundOnly");
    const bool hideBackground = hide && hide->type == json::Value::Type::Bool && hide->boolean;
    Asset asset;
    Layer source;
    std::shared_ptr<const ImagePixels> image;
    VideoSourceFactory* factory = nullptr;
    CompositionId parentId{};
    u64 session = 0, revision = 0;
    u32 width = 0, height = 0, compW = 0, compH = 0;
    f64 fps = 30.0;
    FrameIndex current{0}, compDuration{0};
    {
        std::lock_guard render(renderMutex_);
        std::lock_guard lock(modelMutex_);
        drain_commands_locked();
        if (exportActive_.load(std::memory_order_acquire)) return area_error("busy", "Aguarde a exportação terminar.");
        const Composition* comp = current_composition();
        if (!project_ || !comp) return area_error("project", "Abra uma composição para analisar.");
        if (scene && !gpu_) return area_error("capture", "A prévia precisa estar disponível para capturar a cena.");
        if (comp->layers().count() >= kMaxLayerCount || comp->nesting_depth() + 1 >= kMaxNestingDepth ||
            project_->timeline().composition_count() >= 256)
            return area_error("limit", "A composição atingiu o limite de camadas ou grupos.");
        session = projectSession_;
        revision = modelRevision_.load(std::memory_order_acquire);
        parentId = project_->timeline().current();
        compW = comp->width();
        compH = comp->height();
        fps = comp->fps();
        current = editing_frame_locked();
        compDuration = comp->duration();
        if (!scene) {
            const Layer* selected = comp->layer(sourceId);
            if (!selected || selected->locked || !selected->visible ||
                selected->adjustment || selected->guide ||
                selected->offset.value < 0 || selected->duration().value <= 0 ||
                (selected->kind != LayerKind::Image && selected->kind != LayerKind::Video))
                return area_error("source", "Selecione uma imagem ou um vídeo visível na composição atual.");
            const auto* mediaAsset = project_->asset(selected->source);
            if (!mediaAsset || (selected->kind == LayerKind::Video && !mediaAsset->has_video()))
                return area_error("media", "A mídia original não está disponível.");
            // Estes efeitos precisam de acesso à mídia original, que neste
            // caso fica atrás da nova pré-composição. A captura da cena
            // conserva a aparência deles no quadro escolhido.
            if (std::any_of(selected->effects.begin(), selected->effects.end(), [](const EffectInstance& effect) {
                return effect.enabled && (effect.type == effect_type_id(effect_keys::kRotobrush) ||
                    effect.type == effect_type_id(effect_keys::kBackgroundRemove) ||
                    effect.type == effect_type_id(effect_keys::kDepthMap) ||
                    effect.type == effect_type_id(effect_keys::kAreaDeepLight));
            })) return area_error("effects", "Para conservar o recorte desta camada, analise a cena atual.");
            source = *selected;
            asset = *mediaAsset;
            if (source.kind == LayerKind::Image) {
                const auto found = images_.find(source.source.pack());
                if (found != images_.end()) image = found->second;
                if (!image) return area_error("media", "A imagem original não está disponível.");
                width = image->width;
                height = image->height;
            } else {
                bridge::LayerDetailPOD detail{};
                if (!fill_layer_detail_locked(sourceLayer, detail) || !detail.sourceWidth || !detail.sourceHeight)
                    return area_error("media", "Não consegui ler as dimensões do vídeo.");
                width = detail.sourceWidth;
                height = detail.sourceHeight;
                factory = media_.factory();
                if (!factory) return area_error("media", "O leitor de vídeo não está disponível.");
            }
        }
    }
    // A foto pode estar só no arquivo: volta aqui, fora da trava do modelo.
    if (image) {
        image = load_image_pixels(image);
        if (!image || image->rgba.empty()) return area_error("media", "A imagem original não está disponível.");
    }
    if (scene) {
        areaDeepLightProgress_.store(10, std::memory_order_relaxed);
        auto capture = std::make_shared<ImagePixels>();
        const u32 side = sizeof(void*) <= 4 || low_memory_device() ? 768u : 1440u;
        if (!capture_frame_rgba(side, capture->rgba, capture->width, capture->height).ok())
            return area_error("capture", "Não consegui capturar o quadro atual.");
        width = capture->width;
        height = capture->height;
        image = std::move(capture);
        source.kind = LayerKind::Image;
        source.start = FrameIndex{std::clamp<i64>(current.value, 0, std::max<i64>(0, compDuration.value - 1))};
        source.end = FrameIndex{std::min(std::max(compDuration.value, source.start.value + 1),
            source.start.value + std::max<i64>(1, std::llround(3 * fps)))};
        source.transform.scale = Vec3{static_cast<f32>(compW) / width, static_cast<f32>(compH) / height, 1.0f};
        asset.kind = AssetKind::Image;
        asset.name = title;
        asset.originalFilename = "Area Deep Light.png";
        asset.video.width = width;
        asset.video.height = height;
        asset.contentHash = storage::content_hash(image->rgba.data(), image->rgba.size());
    }
    if (cancelled()) return area_error("cancelled", "Análise cancelada.");
    if (!width || !height || width > 16384 || height > 16384 || source.offset.value >
        std::numeric_limits<i64>::max() - source.duration().value)
        return area_error("media", "As dimensões ou o tempo da mídia não puderam ser lidos.");

    bool sourceHasAlpha = false;
    if (passes && image) {
        for (size_t i = 3; i < image->rgba.size(); i += 4) {
            if (image->rgba[i] != 255) { sourceHasAlpha = true; break; }
        }
    } else if (passes && is_image_sequence(asset.sourcePath)) {
        ImageSequenceSpec sequence;
        if (decode_image_sequence(asset.sourcePath, sequence) && sequence.alpha != SequenceAlphaMode::Ignore) {
            namespace fs = std::filesystem;
            const auto path = fs::u8path(resolve_asset_path(sequence.directory)) / fs::u8path(sequence.file_name(sequence.first));
            const auto utf8 = path.u8string();
            SequenceFrameHeader header;
            sourceHasAlpha = read_sequence_frame_header(std::string(utf8.begin(), utf8.end()), header).ok() && header.hasAlpha;
        }
    }
    const bool authoredMatte = cinematic && hideBackground && has_independent_matte(source);
    const bool prepareForeground = passes ? hideBackground && !sourceHasAlpha && !authoredMatte : !pbr || hideBackground;
    const auto sourceKeyFor = prepareForeground ? Renderer::foreground_source_key : Renderer::depth_source_key;

    areaDeepLightProgress_.store(30, std::memory_order_relaxed);
    const bool still = source.kind == LayerKind::Image;
    const u64 sourceKey = sourceKeyFor(source.source.pack(), asset);
    // The renderer owns queue lifecycle. Serialize this short enqueue with
    // device recovery and project close, then let the worker infer unlocked.
    std::unique_lock submit(renderMutex_);
    std::shared_ptr<ai::DepthMapService> service;
    {
        std::lock_guard lock(modelMutex_);
        if (!project_ || projectSession_ != session || project_->timeline().current() != parentId ||
            modelRevision_.load(std::memory_order_acquire) != revision ||
            exportActive_.load(std::memory_order_acquire))
            return area_error("changed", "A composição mudou durante a análise.");
        service = prepareForeground ? renderer_.foreground_analysis_service() : renderer_.depth_analysis_service();
    }
    if (cancelled()) return area_error("cancelled", "Análise cancelada.");
    if (!service) return area_error("analysis", "A análise de primeiro plano não está disponível.");
    service->retry_failed();
    u64 key = 0;
    if (still) {
        key = Renderer::foreground_image_key(sourceKey, width, height);
        (void)service->image(key, image->rgba.data(), width, height, width * 4, 4, false);
    } else {
        const f64 mediaFps = asset.video.fps > 0 ? asset.video.fps : fps;
        const FrameIndex at{std::clamp(current.value, source.start.value, source.end.value - 1)};
        f64 index = source.source_frame(at) * (mediaFps / fps);
        if (!std::isfinite(index) || index > 1.e12) return area_error("media", "Não consegui ler o quadro do clipe.");
        index = std::max(0.0, std::floor(index + 1e-3));
        if (asset.video.frameCount.value > 0) index = std::min(index, static_cast<f64>(asset.video.frameCount.value - 1));
        key = Renderer::foreground_video_key(sourceKey, static_cast<i64>(index));
        (void)service->video(key, factory, asset, sourceKey,
            std::llround(index * 1.e6 / mediaFps), std::max<i64>(1, std::llround(1.e6 / mediaFps)), false);
    }
    submit.unlock();
    const auto begin = Clock::now();
    ai::DepthMapPtr prepared;
    while (!(prepared = service->cached(key))) {
        if (cancelled()) return area_error("cancelled", "Análise cancelada.");
        const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - begin).count();
        if (elapsed >= 30000 || service->activity_state() != 1) {
            // The worker publishes the map before going idle.
            prepared = service->cached(key);
            if (!prepared) return area_error("analysis", "Não consegui analisar esta mídia.");
            break;
        }
        if (elapsed >= 800) areaDeepLightProgress_.store(55, std::memory_order_relaxed);
        std::this_thread::sleep_for(std::chrono::milliseconds(25));
    }
    if (prepareForeground) {
        const auto& matte = prepared->disparity;
        const auto solid = std::count_if(matte.begin(), matte.end(), [](f32 p) { return std::isfinite(p) && p >= .6f; });
        if (matte.size() != ai::ForegroundEstimator::kPixels || solid < static_cast<std::ptrdiff_t>(matte.size() / 500))
            return area_error("subject", cinematic
                ? "Desenhe uma máscara no clipe ou desative o recorte automático."
                : "Não encontrei primeiro plano suficiente para separar.");
    }
    areaDeepLightProgress_.store(75, std::memory_order_relaxed);
    if (scene) {
        namespace fs = std::filesystem;
        std::error_code ec;
        if (config_.documentsDirectory.empty()) return area_error("storage", "A pasta de mídia não está disponível.");
        const std::u8string documents(config_.documentsDirectory.begin(), config_.documentsDirectory.end());
        const fs::path folder = fs::path(documents) / "Media" /
            ("area-deep-light-" + std::to_string(asset.contentHash) + "-" + std::to_string(width) + "x" + std::to_string(height));
        fs::create_directories(folder, ec);
        if (ec) return area_error("storage", "Não consegui criar a pasta de mídia.");
        const auto utf = (folder / "frame.png").u8string();
        const std::string path(utf.begin(), utf.end());
        std::vector<u8> png;
        if (!encode_png(image->rgba.data(), width, height, true, png).ok() ||
            !fileio::write_atomic(path, png.data(), png.size()).ok())
            return area_error("storage", "Não consegui salvar o quadro capturado.");
        const auto directory = folder.u8string();
        (void)storage::mark_derived(std::string(directory.begin(), directory.end()));
        asset.sourcePath = store_asset_path(path);
    }
    if (cancelled()) return area_error("cancelled", "Análise cancelada.");

    std::lock_guard lock(modelMutex_);
    drain_commands_locked();
    if (!project_ || projectSession_ != session || project_->timeline().current() != parentId ||
        modelRevision_.load(std::memory_order_acquire) != revision ||
        (scene && editing_frame_locked() != current) || exportActive_.load(std::memory_order_acquire))
        return area_error("changed", "A composição mudou durante a análise.");
    Timeline& timeline = project_->timeline();
    Composition* parent = timeline.composition(parentId);
    if (!parent) return area_error("changed", "A composição mudou durante a análise.");
    if (scene && image->rgba.size() + sizeof(ImagePixels) > source_asset_room_locked())
        return area_error("memory", "Memória insuficiente para guardar o quadro capturado.");
    const ParameterRegistry* roto = effectRegistry_.params(effect_type_id(effect_keys::kRotobrush));
    const ParameterRegistry* light = effectRegistry_.params(effect_type_id(effect_keys::kAreaDeepLight));
    if (!roto || !light || roto->count() <= ai::kRotoAreaSplitParam ||
        light->count() <= (passes ? area_light_param::kIntrinsic : area_light_param::kOutput))
        return area_error("unsupported", "Os efeitos de recorte e iluminação não estão disponíveis.");
    Layer outer = source;
    outer.name = title;
    outer.kind = LayerKind::Composition;
    outer.source = {};
    outer.speed = 1.f;
    outer.reversed = false;
    outer.loopMedia = false;
    outer.timeRemap = {};
    outer.timeRemapEnabled = false;
    outer.timeRemapLegacyTracks.clear();
    outer.frameBlend = 0;
    outer.vectorBlur = 0.0f;
    outer.tracks.remove_if([](const Track& track) { return track.property == TrackProperty::Speed; });
    if (authoredMatte) {
        outer.masks.clear();
        outer.tracks.remove_if([](const Track& track) { return track.property == TrackProperty::MaskParam; });
    }
    const i32 sourceZ = scene ? -1 : parent->z_index_of(sourceId);
    if (!scene && !parent->layer(sourceId)) return area_error("changed", "A camada mudou durante a análise.");
    const u32 depth = parent->nesting_depth() + 1;
    const CompositionId childId = timeline.create_composition(title, width, height, fps);
    if (!childId.valid()) return area_error("memory", "Não consegui criar o grupo de recorte.");
    LayerId published{};
    AssetId addedAsset{};
    bool committed = false;
    const auto cleanup = [&](const bool*) {
        if (committed) return;
        if (Composition* out = timeline.composition(parentId); out && published.valid()) (void)out->remove_layer(published);
        (void)timeline.remove_composition(childId);
        if (addedAsset.valid()) {
            images_.erase(addedAsset.pack());
            (void)project_->remove_asset(addedAsset);
        }
    };
    const std::unique_ptr<const bool, decltype(cleanup)> rollback(&committed, cleanup);
    Composition* child = timeline.composition(childId);
    parent = timeline.composition(parentId);
    if (!child || !parent) return area_error("memory", "Não consegui criar o grupo de recorte.");
    child->set_duration(FrameIndex{source.offset.value + source.duration().value});
    child->set_nesting_depth(depth);
    child->set_transparent_background(true);
    if (scene) {
        addedAsset = project_->add_asset(asset);
        if (!addedAsset.valid()) return area_error("memory", "Não consegui guardar o quadro capturado.");
        images_.emplace(addedAsset.pack(), image);
        source.source = addedAsset;
        const u64 storedSource = sourceKeyFor(addedAsset.pack(), asset);
        service->store_image(Renderer::foreground_image_key(storedSource, width, height), prepared);
    }
    const auto addLayer = [&](Layer layer) {
        const LayerId id = child->add_layer(layer.kind, layer.name);
        if (Layer* entry = child->layer(id)) {
            layer.trackId = entry->trackId;
            *entry = std::move(layer);
        }
        return id;
    };
    LayerId bgId{}, fgId{};
    u32 lightEffect = 0, maskEffect = 0;
    const bool hasCutout = hideBackground || sourceHasAlpha;
    if (cinematic && hasCutout && !cinematic_stage(*child, source, options))
        return area_error("memory", "Não consegui criar o fundo da cena de luz.");
    if (passes) {
        // Every view shares the source and its clock. Hidden passes stay
        // editable without rendering or running inference until viewed.
        const auto* names = options.get("passNames");
        constexpr std::array fallbackNames{"Original", "Alfa", "Profundidade", "Normais",
            "Cor base", "Rugosidade", "Especular", "Metálico"};
        constexpr std::array outputs{AreaLightOutput::Classic, AreaLightOutput::Alpha,
            AreaLightOutput::Depth, AreaLightOutput::Normals, AreaLightOutput::BaseColor,
            AreaLightOutput::Roughness, AreaLightOutput::Specular, AreaLightOutput::Metallic};
        for (size_t index = 0; index < fallbackNames.size(); ++index) {
            const json::Value* label = names && names->is_array() && index < names->array.size()
                ? &names->array[index] : nullptr;
            Layer pass = area_media(source, area_title(label, fallbackNames[index]));
            pass.visible = false;
            pass.muted = true;
            if (index != 0) {
                if (authoredMatte) copy_area_matte(pass, source);
                else if (!sourceHasAlpha && (hideBackground || (!cinematic && outputs[index] == AreaLightOutput::Alpha)))
                    area_mask(pass, *roto, ai::kRotoAreaSplitSubject);
                area_light(pass, *light, outputs[index], outputs[index] >= AreaLightOutput::Normals);
            }
            if (!addLayer(std::move(pass)).valid())
                return area_error("memory", "Não consegui criar as camadas dos passes.");
        }
    }
    if (cinematic && hasCutout && !cinematic_particles(*child, source, options, effectRegistry_))
        return area_error("analysis", "Não consegui adicionar as partículas à cena de luz.");
    if (passes || pbr) {
        Layer relit = area_media(source, relightName);
        if (authoredMatte) copy_area_matte(relit, source);
        else if (hideBackground && !sourceHasAlpha)
            maskEffect = area_mask(relit, *roto, ai::kRotoAreaSplitSubject);
        lightEffect = area_light(relit, *light, AreaLightOutput::Relight, passes);
        if (cinematic && !cinematic_light(relit, effectRegistry_, *light))
            return area_error("unsupported", "Os controles da cena de luz não estão disponíveis.");
        fgId = addLayer(std::move(relit));
    } else {
        bgId = addLayer(area_part(source, backgroundName, false, hideBackground, *roto, *light, still));
        Layer subject = area_part(source, subjectName, true, hideBackground, *roto, *light, still);
        lightEffect = subject.effects.back().id;
        maskEffect = subject.effects.front().id;
        fgId = addLayer(std::move(subject));
    }
    if (!fgId.valid() || (!passes && !pbr && !bgId.valid()))
        return area_error("memory", "Não consegui criar as camadas de iluminação.");
    if (cinematic &&
        ((!hasCutout && !cinematic_particles(*child, source, options, effectRegistry_)) ||
         !cinematic_grade(*child, source, options, effectRegistry_)))
        return area_error("analysis", "Não consegui concluir a cena de luz.");
    child->rebuild_draw_order();
    if (cancelled()) return area_error("cancelled", "Análise cancelada.");

    areaDeepLightProgress_.store(90, std::memory_order_relaxed);
    history_.before_mutation(*parent, parentId, "Area Deep Light");
    published = parent->add_layer(LayerKind::Composition, title);
    Layer* group = parent->layer(published);
    if (!group) return area_error("memory", "Não consegui adicionar o grupo à composição.");
    outer.nested.composition = childId;
    // Keep the hidden original on its own track so Edit-mode gestures never
    // move the original and its new split together as overlapping segments.
    outer.trackId = group->trackId;
    *group = std::move(outer);
    if (sourceZ >= 0) (void)parent->reorder_layer(published, static_cast<u32>(sourceZ + 1));
    const i64 contentFrame = cinematic
        ? source.offset.value + (std::clamp(current.value, source.start.value, source.end.value - 1) - source.start.value)
        : source.offset.value;
    json::Writer output;
    auto result = output.begin_object().key("ok").value(true).key("layer").value(static_cast<i64>(published.pack()))
        .key("foreground").value(static_cast<i64>(fgId.pack())).key("background").value(static_cast<i64>(bgId.pack()))
        .key("lightEffect").value(lightEffect).key("maskEffect").value(maskEffect)
        .key("mode").value(std::string(scene ? "scene" : still ? "image" : "video"))
        .key("startFrame").value(source.start.value).key("contentFrame").value(contentFrame)
        .end_object().str();
    std::vector<u64> selected{published.pack()};
    if (Layer* original = !scene ? parent->layer(sourceId) : nullptr) {
        original->visible = false;
        original->muted = true;
        original->solo = false;
    }
    parent->rebuild_draw_order();
    selection_ = std::move(selected);
    bump_model_revision_locked();
    project_->mark_dirty();
    configure_playback_locked(parent);
    request_render();
    committed = true;
    areaDeepLightProgress_.store(100, std::memory_order_relaxed);
    return result;
} catch (const std::bad_alloc&) {
    return area_error("memory", "Memória insuficiente para concluir o recorte.");
} catch (...) {
    return area_error("analysis", "Não consegui concluir a análise desta mídia.");
}

} // namespace aurea
