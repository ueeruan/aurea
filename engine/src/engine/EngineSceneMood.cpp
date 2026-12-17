// =============================================================================
//  Aurea / engine / EngineSceneMood.cpp
//
//  Ambientes prontos, tipos de chão e cartões do painel Ambiente 3D
//  (scene3d/SceneMood.hpp). Cada escolha é um passo de desfazer, e a escolha
//  acesa sai do estado da cena (nada novo no arquivo do projeto).
// =============================================================================
#include "aurea/Engine.hpp"

#include "aurea/scene3d/SceneMood.hpp"

#include <algorithm>
#include <cmath>

namespace aurea {
namespace {

bool near(f32 a, f32 b) noexcept { return std::fabs(a - b) <= 1e-4f * std::max(1.0f, std::fabs(b)); }

void default_floor_surface(FloorSettings& fl) noexcept {
    const FloorSettings d;
    fl.color = d.color; fl.roughness = d.roughness; fl.reflectivity = 0.15f;
    fl.contactShadow = d.contactShadow; fl.fade = 10.0f;
}

scene3d::FloorLook look_of(const FloorSettings& fl) noexcept {
    using scene3d::FloorLook;
    if (fl.mode == 0) return FloorLook::None;
    if (fl.mode == 2) return FloorLook::ShadowOnly;
    if (fl.wetness > 0.005f) return FloorLook::Wet;
    return fl.reflectivity >= 0.6f && fl.roughness <= 0.3f ? FloorLook::Mirror : FloorLook::Matte;
}

} // namespace

bool Engine::apply_scene3d_mood(u32 index) noexcept {
    if (index >= scene3d::kSceneMoodCount) return false;
    const scene3d::SceneMood& m = scene3d::scene_mood(index);
    std::lock_guard<std::mutex> lock(modelMutex_);
    drain_commands_locked();
    Composition* comp = project_ ? current_composition() : nullptr;
    if (!comp) return false;
    history_.before_mutation(*comp, project_->timeline().current(), "ambiente pronto 3D");
    EnvironmentSettings& env = comp->environment();
    // A luz pronta vence o HDRI importado (o arquivo continua no projeto). O
    // "mostrar no fundo" é da pessoa: pode haver um vídeo atrás da cena.
    env.hdri = AssetId{};
    env.studioPreset = m.studio;
    env.intensity = m.intensity;
    env.rotation = m.rotation;
    FloorSettings& fl = comp->floor();
    fl.mode = m.floorMode;
    fl.color = Color{m.floorColor.x, m.floorColor.y, m.floorColor.z, 1.0f};
    fl.roughness = m.floorRoughness;
    fl.reflectivity = m.floorReflectivity;
    fl.contactShadow = m.floorContact;
    fl.fade = m.floorFade;
    fl.wetness = m.wetness;
    fl.puddleSize = m.puddleSize;
    PostProcessSettings& pp = comp->post_process();
    pp.fog = m.fog;
    pp.fogDensity = m.fogDensity;
    pp.fogColor = Vec4{m.fogColor.x, m.fogColor.y, m.fogColor.z, m.fogRays};
    pp.bloom = m.bloom;
    pp.bloomIntensity = m.bloomIntensity;
    pp.bloomThreshold = m.bloomThreshold;
    pp.toneMapper = m.toneMapper;
    pp.exposure = m.exposure;
    bump_model_revision_locked();
    comp->touch();
    project_->mark_dirty();
    request_render();
    return true;
}

i32 Engine::scene3d_mood() noexcept {
    std::lock_guard<std::mutex> lock(modelMutex_);
    const Composition* comp = project_ ? current_composition() : nullptr;
    if (!comp || comp->environment().hdri.valid()) return -1;
    const EnvironmentSettings& env = comp->environment();
    const FloorSettings& fl = comp->floor();
    const PostProcessSettings& pp = comp->post_process();
    for (u32 i = 0; i < scene3d::kSceneMoodCount; ++i) {
        const scene3d::SceneMood& m = scene3d::scene_mood(i);
        if (env.studioPreset != m.studio || fl.mode != m.floorMode || pp.fog != m.fog || pp.toneMapper != m.toneMapper) continue;
        // Girar, intensidade e afins são ajustes em cima do pronto: ele segue aceso.
        // O chão só conta quando aparece.
        if (m.floorMode == 1 && !(near(fl.color.r, m.floorColor.x) && near(fl.color.g, m.floorColor.y) && near(fl.color.b, m.floorColor.z)
                                  && near(fl.wetness, m.wetness))) continue;
        if (m.fog && !(near(pp.fogColor.x, m.fogColor.x) && near(pp.fogColor.y, m.fogColor.y) && near(pp.fogColor.z, m.fogColor.z))) continue;
        return static_cast<i32>(i);
    }
    return -1;
}

bool Engine::set_scene_floor_look(u32 index) noexcept {
    using scene3d::FloorLook;
    if (index >= scene3d::kFloorLookCount) return false;
    std::lock_guard<std::mutex> lock(modelMutex_);
    drain_commands_locked();
    Composition* comp = project_ ? current_composition() : nullptr;
    if (!comp) return false;
    FloorSettings& fl = comp->floor();
    const FloorLook want = static_cast<FloorLook>(index), now = look_of(fl);
    if (want == now) return true;
    history_.before_mutation(*comp, project_->timeline().current(), "tipo de chao 3D");
    // A cor escolhida fica; só o chão preto do espelho volta ao padrão.
    const bool blackMirror = fl.reflectivity >= 0.6f && fl.color.r < 0.05f && fl.color.g < 0.05f && fl.color.b < 0.05f;
    switch (want) {
        case FloorLook::None: fl.mode = 0; break;
        case FloorLook::ShadowOnly:
            fl.mode = 2;
            fl.wetness = 0.0f;
            if (fl.contactShadow < 0.05f) fl.contactShadow = FloorSettings{}.contactShadow;
            break;
        case FloorLook::Matte:
            fl.mode = 1;
            fl.wetness = 0.0f;
            if (blackMirror) default_floor_surface(fl);
            fl.reflectivity = std::min(fl.reflectivity, 0.15f);
            break;
        case FloorLook::Mirror:
            fl = FloorSettings{};
            fl.mode = 1;
            fl.color = Color{0.012f, 0.012f, 0.014f, 1.0f};
            fl.roughness = 0.06f; fl.reflectivity = 0.9f; fl.contactShadow = 0.8f; fl.fade = 24.0f;
            break;
        case FloorLook::Wet:
            fl.mode = 1;
            if (blackMirror) default_floor_surface(fl);
            fl.reflectivity = std::clamp(fl.reflectivity, 0.2f, 0.5f);
            fl.fade = std::max(fl.fade, 16.0f);
            fl.wetness = 0.6f;
            break;
    }
    bump_model_revision_locked();
    comp->touch();
    project_->mark_dirty();
    request_render();
    return true;
}

u32 Engine::scene_floor_look() noexcept {
    std::lock_guard<std::mutex> lock(modelMutex_);
    const Composition* comp = project_ ? current_composition() : nullptr;
    return comp ? static_cast<u32>(look_of(comp->floor())) : 0u;
}

bool Engine::scene_card_preview(u32 kind, u32 index, u32 width, u32 height, std::vector<u8>& out) noexcept {
    out.clear();
    if (kind > static_cast<u32>(scene3d::SceneCard::Floor)) return false;
    out = scene3d::render_scene_card(static_cast<scene3d::SceneCard>(kind), index, width, height);
    return !out.empty();
}

} // namespace aurea
