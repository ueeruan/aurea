// =============================================================================
//  1.1.6 "Cena 3D (IA)": um toque transforma uma imagem, PNG ou vídeo em uma
//  cena com profundidade real. A camada vira um relevo 3D pelo mapa de
//  profundidade da IA (Relevo 3D), o sujeito pode ir para uma camada própria
//  com o fundo removido, uma câmera 3D faz o movimento (aproximar, lateral,
//  orbitar ou subir) e a luz volumétrica põe feixes, névoa e poeira no ar.
//
//  Tudo são camadas e efeitos comuns do projeto: depois do toque, cada parte
//  continua editável (e um único Desfazer volta tudo).
// =============================================================================
#include "aurea/Engine.hpp"
#include "aurea/effects/DepthRelief.hpp"
#include "aurea/effects/EffectRegistry.hpp"
#include "aurea/project/Presets.hpp"
#include "aurea/scene3d/SceneRenderer.hpp"
#include <algorithm>
#include <cmath>

namespace aurea {
namespace {

std::string scene_error(const char* code, const char* message) {
    json::Writer w;
    return w.begin_object().key("ok").value(false).key("error").value(std::string(code))
        .key("message").value(std::string(message)).end_object().str();
}

bool flag(const json::Value& options, const char* key, bool fallback) {
    const auto* v = options.get(key);
    return v && v->type == json::Value::Type::Bool ? v->boolean : fallback;
}

f32 number(const json::Value& options, const char* key, f32 fallback, f32 lo, f32 hi) {
    const auto* v = options.get(key);
    if (!v || !v->is_number() || !std::isfinite(v->number)) return fallback;
    return std::clamp(static_cast<f32>(v->number), lo, hi);
}

std::string option_text(const json::Value& options, const char* key, const char* fallback) {
    const auto* v = options.get(key);
    if (v && v->is_string() && !v->string.empty() && v->string.size() <= 120 &&
        std::none_of(v->string.begin(), v->string.end(), [](char c) { return static_cast<unsigned char>(c) < 0x20; }))
        return v->string;
    return fallback;
}

EffectInstance* add_effect(Layer& layer, const EffectRegistry& registry, const char* key, bool front = false) {
    const EffectTypeId type = effect_type_id(key);
    const ParameterRegistry* params = registry.params(type);
    if (!params || layer.effects.size() >= kMaxEffectCount) return nullptr;
    EffectInstance fx;
    fx.id = layer.alloc_effect_id();
    fx.type = type;
    initialize_instance(fx, *params);
    layer.modelEffects = true;
    if (front) {
        layer.effects.insert(layer.effects.begin(), std::move(fx));
        return &layer.effects.front();
    }
    layer.effects.push_back(std::move(fx));
    return &layer.effects.back();
}

void set(EffectInstance& fx, const ParameterRegistry& params, const char* name, ParamValue value) {
    const u32 index = params.find(name);
    if (index < fx.params.size()) fx.params[index].constant = value;
}

} // namespace

const char* Engine::depth_scene_move_name(DepthSceneMove move) noexcept {
    switch (move) {
        case DepthSceneMove::None: return "none";
        case DepthSceneMove::Dolly: return "dolly";
        case DepthSceneMove::Truck: return "truck";
        case DepthSceneMove::Orbit: return "orbit";
        case DepthSceneMove::Crane: return "crane";
    }
    return "none";
}

std::string Engine::depth_scene(u64 sourceLayer, const std::string& requestJson) noexcept try {
    json::Value options;
    if (requestJson.size() > 4096 || !json::parse(requestJson.empty() ? "{}" : requestJson, options) || !options.is_object())
        return scene_error("request", "Pedido inválido.");
    const bool separate = flag(options, "separate", true);
    const bool light = flag(options, "light", true);
    // Estilo da luz: "dark3d" (padrão) = Luz 3D — a cena no escuro e uma luz
    // pontual de verdade passando pela malha (o método Mir 3 / Blender dos
    // tutoriais de "depth map 3D lighting"); "volumetric" = feixes e névoa.
    const bool dark3d = option_text(options, "lightStyle", "dark3d") != std::string("volumetric");
    const bool sweep = flag(options, "sweep", true);
    const f32 strength = number(options, "strength", 50.0f, 0.0f, 100.0f) / 50.0f;   // 1 = padrão
    const f32 depthAmount = number(options, "depth", 50.0f, 0.0f, 100.0f) / 50.0f;
    DepthSceneMove move = DepthSceneMove::Dolly;
    if (const auto* m = options.get("move"); m && m->is_string()) {
        bool known = false;
        for (DepthSceneMove candidate : {DepthSceneMove::None, DepthSceneMove::Dolly, DepthSceneMove::Truck,
                                         DepthSceneMove::Orbit, DepthSceneMove::Crane})
            if (m->string == depth_scene_move_name(candidate)) { move = candidate; known = true; }
        if (!known) return scene_error("request", "Movimento de câmera desconhecido.");
    }

    // A luz no lugar dela: a região clara mais forte da foto (ou do quadro do
    // vídeo no cursor), antes dos locks porque a captura renderiza.
    bool lightFound = false;
    Vec2 lightAuto{};
    if (light && !options.get("lightAt")) {
        std::shared_ptr<const ImagePixels> still;
        bool captureVideo = false;
        Vec3 pos{}, scl{1, 1, 1}, anchor{};
        f32 mw = 0, mh = 0;
        u32 cw = 0, ch = 0;
        {
            std::lock_guard<std::mutex> lock(modelMutex_);
            const Composition* c = project_ ? current_composition() : nullptr;
            const Layer* l = c ? c->layer(LayerId::unpack(sourceLayer)) : nullptr;
            const Asset* a = l && project_ ? project_->asset(l->source) : nullptr;
            if (l && a) {
                if (l->kind == LayerKind::Image) {
                    if (const auto found = images_.find(l->source.pack()); found != images_.end()) still = found->second;
                } else if (l->kind == LayerKind::Video && l->visible && a->video.width && a->video.height) {
                    const FrameIndex now = editing_frame_locked();
                    captureVideo = now >= l->start && now < l->end && std::fabs(l->transform.rotation.z) < 0.5f;
                    pos = l->transform.position; scl = l->transform.scale; anchor = l->transform.anchor;
                    mw = static_cast<f32>(a->video.width); mh = static_cast<f32>(a->video.height);
                    cw = c->width(); ch = c->height();
                }
            }
        }
        still = load_image_pixels(still);   // pode vir do arquivo: fora da trava do modelo
        if (still && !still->rgba.empty()) {
            lightFound = depth_relief::find_light(still->rgba.data(), still->width, still->height, lightAuto);
        } else if (captureVideo && cw && ch) {
            std::vector<u8> frame;
            u32 fw = 0, fh = 0;
            Vec2 at{};
            if (capture_frame_rgba(320, frame, fw, fh).ok() && fw && fh && depth_relief::find_light(frame.data(), fw, fh, at)) {
                // Quadro da composição → px do vídeo (sem rotação nem pai).
                const f32 lx = ((at.x * cw - pos.x) / (std::fabs(scl.x) > 1e-4f ? scl.x : 1.0f) + anchor.x) / mw;
                const f32 ly = ((at.y * ch - pos.y) / (std::fabs(scl.y) > 1e-4f ? scl.y : 1.0f) + anchor.y) / mh;
                if (lx >= 0.0f && lx <= 1.0f && ly >= 0.0f && ly <= 1.0f) { lightAuto = Vec2{lx, ly}; lightFound = true; }
            }
        }
    }

    // Ordem dos locks do render (render → modelo), como o Remover fundo.
    std::lock_guard<std::mutex> rl(renderMutex_);
    std::lock_guard<std::mutex> lock(modelMutex_);
    drain_commands_locked();
    if (exportActive_.load(std::memory_order_acquire)) return scene_error("busy", "Aguarde a exportação terminar.");
    Composition* comp = project_ ? current_composition() : nullptr;
    if (!comp) return scene_error("project", "Abra uma composição.");
    const LayerId sourceId = LayerId::unpack(sourceLayer);
    Layer* source = comp->layer(sourceId);
    if (!source || source->locked || source->adjustment || source->guide ||
        (source->kind != LayerKind::Image && source->kind != LayerKind::Video))
        return scene_error("source", "Selecione uma imagem, PNG ou vídeo.");
    const Asset* asset = project_->asset(source->source);
    if (!asset) return scene_error("media", "A mídia original não está disponível.");
    const EffectTypeId reliefType = effect_type_id(effect_keys::kDepthRelief);
    if (std::any_of(source->effects.begin(), source->effects.end(), [&](const EffectInstance& e) { return e.type == reliefType; }))
        return scene_error("exists", "Esta camada já é uma Cena 3D: ajuste o efeito Relevo 3D.");
    const ParameterRegistry* reliefParams = effectRegistry_.params(reliefType);
    const EffectTypeId lightType = effect_type_id(dark3d ? effect_keys::kDepthLight : effect_keys::kVolumetricLight);
    const ParameterRegistry* lightParams = effectRegistry_.params(lightType);
    if (!reliefParams || !lightParams) return scene_error("effects", "Os efeitos da Cena 3D não estão disponíveis.");
    const u32 needed = 1u + (light ? 1u : 0u) + (separate ? 1u : 0u);
    if (source->effects.size() + needed > kMaxEffectCount) return scene_error("limit", "A camada já tem efeitos demais.");
    bool hasCamera = comp->active_camera().valid();
    for (u32 i = 0; !hasCamera && i < comp->order().size(); ++i) {
        const Layer* l = comp->layer(comp->order().at(i));
        hasCamera = l && l->kind == LayerKind::Camera && l->visible;
    }
    const bool needCamera = move != DepthSceneMove::None && !hasCamera;
    if (comp->layers().count() + (separate ? 1u : 0u) + (needCamera ? 1u : 0u) > kMaxLayerCount)
        return scene_error("limit", "A composição atingiu o limite de camadas.");

    history_.before_mutation(*comp, project_->timeline().current(), "cena 3D (IA)");
    bump_model_revision_locked();

    // --- Geometria -----------------------------------------------------------
    const f32 mediaW = asset->video.width ? static_cast<f32>(asset->video.width) : std::max(1.0f, source->transform.anchor.x * 2.0f);
    const f32 mediaH = asset->video.height ? static_cast<f32>(asset->video.height) : std::max(1.0f, source->transform.anchor.y * 2.0f);
    const f32 compW = static_cast<f32>(comp->width()), compH = static_cast<f32>(comp->height());
    const auto def = scene3d::default_camera(comp->width(), comp->height());
    const f32 eye = std::max(1.0f, -def.position.z);
    const f32 sx = std::max(1e-3f, std::fabs(source->transform.scale.x));
    // Profundidade em px da camada: ~0.3 do lado maior na tela (padrão), em
    // relação à distância da câmera, e nunca mais que o efeito aceita.
    const f32 screenDepth = 0.3f * std::max(compW, compH) * depthAmount;
    const f32 depthPx = std::clamp(screenDepth / sx, 0.0f, static_cast<f32>(depth_relief::kMaxDepth));
    const f32 focus = 0.35f;
    const f32 farZ = screenDepth * (1.0f - focus), nearZ = -screenDepth * focus;

    source->threeD = true;
    EffectInstance* relief = add_effect(*source, effectRegistry_, effect_keys::kDepthRelief);
    if (!relief) return scene_error("effects", "Não foi possível criar o relevo.");
    set(*relief, *reliefParams, "depth", ParamValue::scalar(depthPx));
    set(*relief, *reliefParams, "focus", ParamValue::scalar(focus * 100.0f));
    const u32 reliefId = relief->id;

    // --- Movimento: quanto a borda do quadro aparece ---------------------------
    f32 travel = 0.0f;   // deslocamento máximo da câmera (px de mundo)
    switch (move) {
        case DepthSceneMove::Truck: case DepthSceneMove::Orbit: travel = 0.06f * compW * strength; break;
        case DepthSceneMove::Crane: travel = 0.05f * compH * strength; break;
        default: break;
    }
    const f32 turn = std::atan2(travel, eye) / kDeg2Rad;   // órbita: gira para olhar o foco
    const f32 dollyX = compW * 0.012f * strength, dollyZ = eye * 0.18f * strength;
    {
        // A camada cresce o bastante para a borda nunca entrar no quadro nas
        // duas pontas do movimento (com o trapézio que o giro da órbita abre).
        const auto cover = [&](f32 dx, f32 dy, f32 dz, f32 yaw) {
            return depth_relief::cover_scale(compW, compH, eye, nearZ, farZ, dx, dy, dz, yaw);
        };
        f32 need = 1.0f;
        switch (move) {
            case DepthSceneMove::Truck: need = std::max(cover(-travel, 0, 0, 0), cover(travel, 0, 0, 0)); break;
            case DepthSceneMove::Orbit: need = std::max(cover(-travel, 0, 0, turn), cover(travel, 0, 0, -turn)); break;
            case DepthSceneMove::Crane: need = std::max(cover(0, -travel, 0, 0), cover(0, travel, 0, 0)); break;
            case DepthSceneMove::Dolly: need = std::max(cover(-dollyX, 0, 0, 0), cover(dollyX, 0, dollyZ, 0)); break;
            case DepthSceneMove::None: break;
        }
        const f32 grow = move == DepthSceneMove::None ? 1.0f : std::min(need + 0.015f, 1.8f);
        source->transform.scale.x *= grow;
        source->transform.scale.y *= grow;
    }

    // --- Luz volumétrica (feixes, névoa, poeira) no fundo --------------------
    u32 lightId = 0;
    if (light) {
        if (EffectInstance* fx = add_effect(*source, effectRegistry_, dark3d ? effect_keys::kDepthLight : effect_keys::kVolumetricLight)) {
            lightId = fx->id;
            Vec2 at{0.32f, 0.34f};
            bool fixedAt = false;
            if (const auto* o = options.get("lightAt"); o && o->is_array() && o->array.size() == 2 &&
                o->array[0].is_number() && o->array[1].is_number()) {
                at = Vec2{std::clamp(static_cast<f32>(o->array[0].number), -0.5f, 1.5f),
                          std::clamp(static_cast<f32>(o->array[1].number), -0.5f, 1.5f)};
                fixedAt = true;
            } else if (lightFound) {
                at = lightAuto;
            }
            set(*fx, *lightParams, "light", ParamValue::vec2(at.x, at.y));
            if (!dark3d) {
                set(*fx, *lightParams, "dust", ParamValue::scalar(flag(options, "dust", true) ? 45.0f : 0.0f));
                set(*fx, *lightParams, "fog", ParamValue::scalar(flag(options, "fog", true) ? 20.0f : 0.0f));
            } else {
                // O halo acompanha o tamanho da mídia (px da camada).
                set(*fx, *lightParams, "halo_size", ParamValue::scalar(std::max(mediaW, mediaH) * 0.045f));
                if (flag(options, "light2", false)) set(*fx, *lightParams, "light2", ParamValue::boolean(true));
                if (sweep && !fixedAt) {
                    // A luz atravessa a cena num arco (da esquerda para a direita,
                    // subindo no meio e passando à frente do sujeito), com
                    // keyframes de verdade: editáveis depois na Posição da luz.
                    const i64 frames = std::max<i64>(2, source->end.value - std::max<i64>(0, source->start.value));
                    const f64 seconds = number(options, "seconds", 0.0f, 0.0f, 600.0f);
                    const i64 span = seconds > 0.0 ? std::min<i64>(frames, std::max<i64>(2, static_cast<i64>(seconds * comp->fps()))) : frames;
                    const FrameIndex a = source->local_time(FrameIndex{std::max<i64>(0, source->start.value)});
                    const u32 idx = lightParams->find("light");
                    const u32 zIdx = lightParams->find("light_z");
                    constexpr int kKeys = 5;
                    for (int k = 0; k < kKeys; ++k) {
                        const f32 t = static_cast<f32>(k) / static_cast<f32>(kKeys - 1);
                        const FrameIndex f{a.value + static_cast<i64>(std::llround(static_cast<f64>(span - 1) * t))};
                        const f32 x = 0.06f + 0.88f * t;
                        const f32 y = 0.46f - 0.24f * std::sin(t * 3.14159265f);
                        const Interpolation ease = Interpolation::EaseInOut;
                        (void)source->tracks.get_or_create(TrackProperty::EffectParam, fx->id, param_track_key(idx, 0)).set(f, x, ease);
                        (void)source->tracks.get_or_create(TrackProperty::EffectParam, fx->id, param_track_key(idx, 1)).set(f, y, ease);
                        // Mais perto da câmera no meio do caminho: passa na frente do rosto.
                        const f32 z = 58.0f + 16.0f * std::sin(t * 3.14159265f);
                        (void)source->tracks.get_or_create(TrackProperty::EffectParam, fx->id, param_track_key(zIdx, 0)).set(f, z, ease);
                    }
                }
            }
        }
        // O relevo lê a imagem pronta: a luz entra antes dele.
        if (source->effects.size() >= 2 && source->effects.back().id == lightId)
            std::rotate(source->effects.end() - 2, source->effects.end() - 1, source->effects.end());
    }

    // --- Sujeito numa camada própria (fundo removido), por cima --------------
    u64 subject = 0;
    u32 subjectMatte = 0;
    bool analyze = false;
    if (separate) {
        const LayerId copyId = comp->duplicate_layer(sourceId, source->start);
        source = comp->layer(sourceId);   // o slotmap pode ter crescido
        Layer* copy = comp->layer(copyId);
        if (copy) {
            copy->name = option_text(options, "subjectName", "Sujeito");
            copy->cutOutgoing = {};
            copy->cutIncoming = {};
            // A MESMA luz do fundo bate no sujeito (luz nas superfícies, feixes
            // e poeira na frente dele); sem som duplicado.
            copy->muted = true;
            for (EffectInstance& e : copy->effects) {
                if (e.type != reliefType) continue;
                // A borda vem do recorte: sem rasgar e sem preencher atrás.
                set(e, *reliefParams, "tear", ParamValue::scalar(0.0f));
                set(e, *reliefParams, "fill", ParamValue::boolean(false));
            }
            // Um pixel à frente: sem disputa de profundidade com o fundo.
            copy->transform.position.z -= 1.0f;
            if (EffectInstance* matte = add_effect(*copy, effectRegistry_, effect_keys::kBackgroundRemove, true)) {
                subjectMatte = matte->id;
                analyze = copy->kind == LayerKind::Video;
            }
            // A luz vem ANTES do recorte: ela lê a imagem inteira (a lâmpada
            // está no fundo) e o recorte deixa só o sujeito já iluminado.
            if (copy->effects.size() >= 2 && copy->effects[1].type == lightType)
                std::swap(copy->effects[0], copy->effects[1]);
            subject = copyId.pack();
            // Com o sujeito por cima, o fundo não rasga: o rasgo em degraus da
            // malha (o mapa é 256²) aparecia em volta do cabelo e das janelas.
            // Liso e suavizado, o que estica fica escondido atrás do sujeito.
            // A contraluz da borda fica só no Sujeito: no fundo (que também tem
            // o sujeito na foto) ela virava um fantasma claro deslocado na órbita.
            if (source) for (EffectInstance& e : source->effects) {
                // (a Luz 3D calcula a contraluz pela malha: no fundo ela só
                // acende atrás do sujeito, não precisa desligar)
                if (e.type == lightType) { if (!dark3d) set(e, *lightParams, "rim", ParamValue::scalar(0.0f)); continue; }
                if (e.type != reliefType) continue;
                set(e, *reliefParams, "tear", ParamValue::scalar(0.0f));
                set(e, *reliefParams, "smooth", ParamValue::scalar(55.0f));
            }
        }
    }
    if (source) source->name = option_text(options, "backgroundName", source->name.c_str());

    // --- Câmera 3D com o movimento ---------------------------------------------
    u64 cameraId = 0;
    if (needCamera && source) {
        const LayerId id = comp->add_layer(LayerKind::Camera, option_text(options, "cameraName", "Câmera da cena"));
        if (Layer* cam = comp->layer(id)) {
            cam->threeD = true;
            cam->camera.affectsLayersBelow = false;
            cam->start = std::max(FrameIndex{0}, source->start);
            cam->end = source->end;
            cam->transform.anchor = Vec3{0, 0, 0};
            cam->transform.position = def.position;
            cam->camera.fov = def.fovY / kDeg2Rad;
            cam->camera.focalLength = camera_focal_from_fov(cam->camera.fov);
            cam->camera.focusDistance = eye;
            cam->camera.nearPlane = def.nearZ;
            cam->camera.active = true;
            // Lente de verdade (Camera Lens Blur do AE, Defocus do Blender): foco
            // no sujeito (a parte perto do relevo), o fundo desfoca pela
            // distância. Editável depois na câmera (Profundidade de campo).
            const bool lens = flag(options, "lens", true);
            const f32 subjectFocus = std::max(def.nearZ + 1.0f, eye + nearZ * 0.6f);
            if (lens) {
                cam->camera.dofEnabled = true;
                cam->camera.focusDistance = subjectFocus;
                cam->camera.aperture = 2.0f;
                cam->camera.blurAmount = 1.0f;
            }
            const i64 frames = std::max<i64>(2, cam->end.value - cam->start.value);
            const f64 seconds = number(options, "seconds", 0.0f, 0.0f, 600.0f);
            const i64 span = seconds > 0.0 ? std::min<i64>(frames, std::max<i64>(2, static_cast<i64>(seconds * comp->fps()))) : frames;
            const FrameIndex a = cam->local_time(cam->start);
            const FrameIndex b{a.value + span - 1};
            const auto key = [&](TrackProperty p, f32 from, f32 to) {
                Track& tr = cam->tracks.get_or_create(p);
                tr.clear();
                (void)tr.set(a, from, Interpolation::EaseInOut);
                (void)tr.set(b, to, Interpolation::EaseInOut);
            };
            const Vec3 c = def.position;
            switch (move) {
                case DepthSceneMove::Dolly:
                    key(TrackProperty::PositionZ, c.z, c.z + dollyZ);
                    key(TrackProperty::PositionX, c.x - dollyX, c.x + dollyX);
                    // O foco acompanha o sujeito enquanto a câmera chega perto.
                    if (lens) key(TrackProperty::FocusDistance, subjectFocus, std::max(def.nearZ + 1.0f, subjectFocus - dollyZ));
                    break;
                case DepthSceneMove::Truck:
                    key(TrackProperty::PositionX, c.x - travel, c.x + travel);
                    break;
                case DepthSceneMove::Orbit: {
                    // Anda de lado e gira para continuar olhando o plano do foco.
                    key(TrackProperty::PositionX, c.x - travel, c.x + travel);
                    key(TrackProperty::RotationY, turn, -turn);
                    break;
                }
                case DepthSceneMove::Crane:
                    key(TrackProperty::PositionY, c.y + travel, c.y - travel);
                    break;
                case DepthSceneMove::None: break;
            }
            cameraId = id.pack();
        }
    }

    project_->mark_dirty();
    request_render();
    // A análise do recorte do vídeo roda aqui (como no Remover fundo), sem
    // bloquear: a interface chama este método fora da thread principal.
    if (analyze && subject) {
        Layer* copy = comp->layer(LayerId::unpack(subject));
        EffectInstance* matte = nullptr;
        if (copy) for (EffectInstance& e : copy->effects) if (e.id == subjectMatte) matte = &e;
        if (copy && matte) (void)renderer_.bg_analyze(*project_, *comp, *copy, *matte, &media_);
    }
    json::Writer w;
    w.begin_object().key("ok").value(true)
        .key("layer").value(static_cast<i64>(sourceLayer))
        .key("relief").value(reliefId)
        .key("light").value(lightId)
        .key("subject").value(static_cast<i64>(subject))
        .key("subjectMatte").value(subjectMatte)
        .key("camera").value(static_cast<i64>(cameraId))
        .key("cameraKept").value(move != DepthSceneMove::None && !needCamera)
        .key("move").value(depth_scene_move_name(move))
        .key("lightStyle").value(std::string(light ? (dark3d ? "dark3d" : "volumetric") : "none"))
        .end_object();
    return w.str();
} catch (...) {
    return scene_error("internal", "Não foi possível montar a cena 3D.");
}

} // namespace aurea
