// =============================================================================
//  Aurea / engine / EngineFaceRigParts.cpp
//
//  Rig 2D v2 — "Separar em partes" (effects/FaceRigParts.hpp). A camada de
//  imagem com o aurea.rig.face vira uma pré-composição "Rig — <camada>":
//
//   - uma camada de imagem por parte, de trás para a frente (cabelo de trás,
//     corpo, pescoço, rosto, olhos, sobrancelhas, nariz, boca, franja, mechas,
//     óculos), cada uma com o aurea.rig.part ligado ao Controle;
//   - o nulo "Controle do rig" em cima, com uma cópia do aurea.rig.face (os
//     mesmos 12 parâmetros e keyframes, as âncoras e a "Física do cabelo").
//
//  Os pixels de cada parte vão para PNGs em Documents/Media (pasta derivada,
//  como a expansão do PSD): o projeto guarda o caminho e reabre igual. A
//  separação (CPU, pesada) roda fora do lock do modelo; o resto é UM passo de
//  desfazer na composição atual. A camada original fica oculta, não apagada.
// =============================================================================
#include "aurea/Engine.hpp"

#include "aurea/character/BodyPose.hpp"
#include "aurea/character/CharacterScan.hpp"
#include "aurea/effects/EffectRegistry.hpp"
#include "aurea/effects/FaceRigPartEdit.hpp"
#include "aurea/effects/FaceRigParts.hpp"
#include "aurea/export/ImageEncode.hpp"
#include "aurea/media/ImageResample.hpp"
#include "aurea/project/FileIO.hpp"
#include "aurea/project/MediaStorage.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>

namespace aurea {
namespace {

using namespace face_rig;

std::atomic<f32> gSplitProgress{1.0f};

void on_split_progress(void*, f32 done) noexcept {
    gSplitProgress.store(0.02f + 0.86f * saturate(done), std::memory_order_relaxed);
}
void on_scan_progress(void*, f32 done) noexcept { on_split_progress(nullptr, 0.6f * saturate(done)); }
void on_build_progress(void*, f32 done) noexcept { on_split_progress(nullptr, 0.6f + 0.4f * saturate(done)); }

void store2(EffectInstance& e, u32 p, Vec2 v) noexcept {
    e.params[p].constant.v[0] = v.x;
    e.params[p].constant.v[1] = v.y;
}

void store_anchors(EffectInstance& e, const Anchors& a) noexcept {
    store2(e, kFaceCenter, a.face);
    store2(e, kFaceSize, a.faceR);
    store2(e, kEyeLeft, a.eye[0]);
    store2(e, kEyeLeftSize, a.eyeR[0]);
    store2(e, kEyeRight, a.eye[1]);
    store2(e, kEyeRightSize, a.eyeR[1]);
    store2(e, kMouth, a.mouth);
    store2(e, kMouthSize, a.mouthR);
    store2(e, kNeck, a.neck);
    store2(e, kHairTop, a.hairTop);
    limbs_to([&](u32 p, Vec2 v) { store2(e, p, v); }, a.limb);
}

/// O olho medido (EyeShape) nas peças dele.
void put_eye(EffectInstance& e, const EyeShape& s) noexcept {
    if (e.params.size() < kPartParamCount) return;
    const EyeShape v = s.ok() ? s : EyeShape{};
    store2(e, kPartParamEyeSpan, Vec2{v.x, v.half});
    store2(e, kPartParamEyeArc, Vec2{v.top, v.low});
    store2(e, kPartParamEyeBend, Vec2{v.slope, v.bend});
    store2(e, kPartParamEyePen, Vec2{v.pen, (v.round ? 1.0f : 0.0f) + (v.fold ? 2.0f : 0.0f)});
    for (u32 k = 0; k < 2; ++k) { store2(e, kPartParamEyeTip0 + 2 * k, v.tip[k]); store2(e, kPartParamEyeTip0To + 2 * k, v.tipTo[k]); }
}

/// A boca aberta medida (MouthCut) na peça dela.
void put_mouth(EffectInstance& e, const MouthCut& c) noexcept {
    if (e.params.size() < kPartParamCount) return;
    const MouthCut v = c.ok() ? c : MouthCut{};
    store2(e, kPartParamMouthSpan, Vec2{v.x, v.half});
    store2(e, kPartParamMouthChord, Vec2{v.y, v.slope});
    store2(e, kPartParamMouthRise, Vec2{v.rise, v.fall});
    store2(e, kPartParamMouthUp, v.up);
    store2(e, kPartParamMouthLow, v.low);
    store2(e, kPartParamMouthPen, Vec2{v.pen, 0.0f});
    store2(e, kPartParamMouthTeeth, v.teeth);
    store2(e, kPartParamMouthTongue, v.tongue);
    store2(e, kPartParamMouthInk, Vec2{static_cast<f32>(v.ink), static_cast<f32>(v.inside)});
    store2(e, kPartParamMouthFill, Vec2{static_cast<f32>(v.enamel), static_cast<f32>(v.flesh)});
}

Vec2 param2(const EffectInstance& e, u32 p) noexcept { return Vec2{e.params[p].constant.v[0], e.params[p].constant.v[1]}; }

EyeShape eye_of(const EffectInstance& e) noexcept {
    EyeShape s;
    if (e.params.size() < kPartParamCount) return s;
    const Vec2 span = param2(e, kPartParamEyeSpan), arc = param2(e, kPartParamEyeArc), bend = param2(e, kPartParamEyeBend);
    s.x = span.x; s.half = span.y; s.top = arc.x; s.low = arc.y; s.slope = bend.x; s.bend = bend.y;
    s.pen = param2(e, kPartParamEyePen).x;
    const u32 flags = static_cast<u32>(std::clamp(std::round(param2(e, kPartParamEyePen).y), 0.0f, 3.0f));
    s.round = flags & 1u;
    s.fold = flags & 2u;
    for (u32 k = 0; k < 2; ++k) { s.tip[k] = param2(e, kPartParamEyeTip0 + 2 * k); s.tipTo[k] = param2(e, kPartParamEyeTip0To + 2 * k); }
    return s;
}

Anchors anchors_of(const EffectInstance& e) noexcept {
    Anchors a;
    a.face = param2(e, kFaceCenter);
    a.faceR = param2(e, kFaceSize);
    a.eye[0] = param2(e, kEyeLeft);
    a.eyeR[0] = param2(e, kEyeLeftSize);
    a.eye[1] = param2(e, kEyeRight);
    a.eyeR[1] = param2(e, kEyeRightSize);
    a.mouth = param2(e, kMouth);
    a.mouthR = param2(e, kMouthSize);
    a.neck = param2(e, kNeck);
    a.hairTop = param2(e, kHairTop);
    limbs_from([&](u32 p) { return param2(e, p); }, a.limb);
    return a;
}

/// Ponto da camada (px) no espaço do PAI dela (a transformação local 2D).
Vec2 local_point(const Transform& t, Vec2 p) noexcept {
    const f32 sx = (p.x - t.anchor.x) * t.scale.x, sy = (p.y - t.anchor.y) * t.scale.y;
    const f32 a = t.rotation.z * kDeg2Rad, c = std::cos(a), s = std::sin(a);
    return Vec2{t.position.x + c * sx - s * sy, t.position.y + s * sx + c * sy};
}

} // namespace

f32 Engine::face_rig_split_progress() const noexcept { return gSplitProgress.load(std::memory_order_relaxed); }

Result<u64> Engine::face_rig_split_parts(u64 layerId, u32 effectId, u64* controllerOut) noexcept {
    if (effectId == kInvalidIndex) return Status{Errc::InvalidArgument};
    return split_character(layerId, effectId, controllerOut);
}

Result<u64> Engine::split_character(u64 layerId, u32 effectId, u64* controllerOut, bool alive) noexcept try {
    if (controllerOut) *controllerOut = 0;
    std::lock_guard<std::recursive_mutex> admission(sourceImportMutex_);
    struct ProgressDone {
        ~ProgressDone() { gSplitProgress.store(1.0f, std::memory_order_relaxed); }
    } progressDone;
    gSplitProgress.store(0.01f, std::memory_order_relaxed);

    // 1) Sob o lock: a imagem, as âncoras, o efeito e onde a camada está.
    std::shared_ptr<const ImagePixels> pixels;
    EffectInstance rigEffect;
    std::vector<Track> rigTracks, transformTracks;
    Transform transform;
    FrameIndex start{0}, end{0}, offset{0};
    LayerId parent{};
    std::string name;
    u64 session = 0, room = 0;
    CompositionId compId{};
    {
        std::lock_guard<std::mutex> lock(modelMutex_);
        if (!project_) return Status{Errc::InvalidState, "nenhum projeto aberto"};
        drain_commands_locked();
        Composition* comp = current_composition();
        Layer* l = comp ? comp->layer(LayerId::unpack(layerId)) : nullptr;
        if (!l || l->kind != LayerKind::Image) return Status{Errc::InvalidArgument, "precisa de uma camada de imagem"};
        if (l->locked) return Status{Errc::InvalidState, "camada travada"};
        const EffectInstance* e = nullptr;
        for (const EffectInstance& item : l->effects)
            if ((item.id == effectId || effectId == kInvalidIndex) && item.type == effect_type_id(kFaceRigKey) && item.params.size() >= kParamCount) e = &item;
        EffectInstance fresh;
        if (!e) {
            const ParameterRegistry* rigParams = effectRegistry_.params(effect_type_id(kFaceRigKey));
            if (effectId != kInvalidIndex || !rigParams) return Status{Errc::NotFound, "camada sem o Rig 2D de rosto"};
            // Personagem novo já nasce vivo: pisca, respira e balança de leve. Com `alive`
            // falso ele fica parado, e só anda o que a pessoa animar.
            fresh.type = effect_type_id(kFaceRigKey);
            initialize_instance(fresh, *rigParams);
            fresh.params[kAutoBlink].constant.v[0] = alive ? 1.0f : 0.0f;
            fresh.params[kIdle].constant.v[0] = alive ? 0.7f : 0.0f;
            fresh.params[kBreathing].constant.v[0] = alive ? 0.5f : 0.0f;
            e = &fresh;
        }
        const auto it = images_.find(l->source.pack());
        if (it == images_.end() || !it->second || !it->second->width || !it->second->height)
            return Status{Errc::MediaSourceMissing, "imagem da camada indisponível"};
        pixels = it->second;
        rigEffect = *e;
        for (u32 i = 0; i < l->tracks.size(); ++i) {
            const Track& t = l->tracks.at(i);
            if (t.property == TrackProperty::EffectParam) {
                if (t.effectIndex == e->id) rigTracks.push_back(t);
            } else if (static_cast<u16>(t.property) <= static_cast<u16>(TrackProperty::SkewY)) {
                transformTracks.push_back(t);
            }
        }
        transform = l->transform;
        start = l->start;
        end = l->end;
        offset = l->offset;
        parent = l->parent;
        name = l->name.empty() ? std::string("Imagem") : l->name;
        session = projectSession_;
        compId = project_->timeline().current();
        room = source_asset_room_locked();
        if (project_->timeline().composition_count() + 1 > 256 || comp->nesting_depth() + 2 > kMaxNestingDepth)
            return Status{Errc::BudgetExceeded, "composições demais"};
    }

    pixels = load_image_pixels(pixels);   // pode vir do arquivo: fora da trava do modelo
    if (!pixels || pixels->rgba.size() < static_cast<usize>(pixels->width) * pixels->height * 4)
        return Status{Errc::MediaSourceMissing, "imagem da camada indisponível"};

    // Pouca memória livre: o personagem sai de uma cópia menor da imagem, no mesmo
    // tamanho na tela, em vez de ser recusado (as partes juntas pesam umas três
    // vezes a imagem).
    const u64 wanted = 3ull * pixels->width * pixels->height * 4;
    if (wanted > room / 2) {
        const f64 k = std::sqrt(static_cast<f64>(room / 2) / static_cast<f64>(wanted));
        auto small = std::make_shared<ImagePixels>();
        small->width = std::max(1u, static_cast<u32>(k * pixels->width));
        const f32 shrink = static_cast<f32>(small->width) / static_cast<f32>(pixels->width);
        small->height = std::clamp(static_cast<u32>(std::lround(shrink * static_cast<f32>(pixels->height))), 1u, pixels->height);
        // Menos que isso não dá para achar olho nem boca.
        if (std::max(small->width, small->height) < 480u) return Status{Errc::BudgetExceeded, "memoria de imagens do projeto esgotada"};
        small->rgba.resize(static_cast<usize>(small->width) * small->height * 4);
        if (!image::resample_area(pixels->rgba.data(), pixels->width, pixels->height, small->rgba.data(), small->width, small->height))
            return Status{Errc::InvalidState, "imagem nao reduzida"};
        transform.anchor.x *= shrink;
        transform.anchor.y *= shrink;
        transform.scale.x /= shrink;
        transform.scale.y /= shrink;
        for (Track& t : transformTracks) {
            const bool anchor = t.property == TrackProperty::AnchorX || t.property == TrackProperty::AnchorY;
            if (!anchor && t.property != TrackProperty::ScaleX && t.property != TrackProperty::ScaleY) continue;
            const f32 by = anchor ? shrink : 1.0f / shrink;
            t.staticValue *= by;
            for (Keyframe& key : t.keys) { key.value *= by; key.tangentIn *= by; key.tangentOut *= by; }
        }
        pixels = std::move(small);
    }

    // 2) Fora do lock: separar e preencher (CPU).
    struct Source { const std::vector<u8>* rgba; u32 width, height; } px{&pixels->rgba, pixels->width, pixels->height};
    character::Upright upright;
    const Vec2 imageSize{static_cast<f32>(pixels->width), static_cast<f32>(pixels->height)};
    // Girar o recorte só quando a transformação da camada aceita o giro por dentro.
    bool canTurn = std::fabs(transform.scale.x - transform.scale.y) < 1e-4f && transform.scale.x > 0.0f && transform.rotation.x == 0.0f
                && transform.rotation.y == 0.0f && transform.skewX == 0.0f && transform.skewY == 0.0f;
    for (const Track& t : transformTracks)
        if (t.property != TrackProperty::PositionX && t.property != TrackProperty::PositionY && t.property != TrackProperty::PositionZ
            && t.property != TrackProperty::RotationZ && t.property != TrackProperty::Opacity && !t.keys.empty()) canTurn = false;
    PartSet set;
    u32 traceVersion = 0;
    {
        // Autotrace: as redes acham o personagem e o recorte sai medido dele.
        // Pontos ajustados à mão dizem QUAL rosto; sem rosto, a separação por cor.
        const Anchors placed = anchors_of(rigEffect);
        const bool byHand = rigEffect.params[kPlaced].constant.v[0] > 2.5f;
        PartLabels labels;
        Anchors measured;
        const bool marked = rigEffect.params[kPlaced].constant.v[0] > 0.5f;
        const auto cut = [&](const Anchors* hint) {
            if (!character::scan_character(pixels->rgba.data(), pixels->width, pixels->height, hint, labels, measured, &on_scan_progress, nullptr, canTurn ? &upright : nullptr)) return false;
            px = upright.turned() ? Source{&upright.rgba, upright.width, upright.height} : Source{&pixels->rgba, pixels->width, pixels->height};
            if (!build_parts(px.rgba->data(), px.width, px.height, measured, labels, set, &on_build_progress, nullptr)) return false;
            (void)character::add_limbs(px.rgba->data(), px.width, px.height, upright.angle, measured, set);
            return true;
        };
        // Sem rosto à vista, valem os pontos que já estão na camada.
        if (cut(byHand ? &placed : nullptr) || (!byHand && marked && cut(&placed))) {
            store_anchors(rigEffect, measured);
            traceVersion = character::kTraceVersion;
        } else {
            set = PartSet{};
            upright = character::Upright{};
            px = Source{&pixels->rgba, pixels->width, pixels->height};
            // Personagem de um toque: sem rosto, não inventa um recorte.
            if (effectId == kInvalidIndex) return Status{Errc::NotFound, "nenhum rosto na imagem"};
            if (!split_parts(px.rgba->data(), px.width, px.height, placed, set, &on_split_progress, nullptr))
                return Status{Errc::InvalidArgument, "nada para separar"};
        }
    }
    if (upright.turned()) {
        // As partes estão na imagem em pé: a camada delas devolve o giro.
        const Vec2 a = upright.from_image(Vec2{transform.anchor.x, transform.anchor.y}, pixels->width, pixels->height);
        transform.anchor = Vec3{a.x, a.y, transform.anchor.z};
        const f32 turn = upright.angle * kRad2Deg;
        transform.rotation.z += turn;
        std::erase_if(transformTracks, [](const Track& t) { return t.property == TrackProperty::AnchorX || t.property == TrackProperty::AnchorY; });
        for (Track& t : transformTracks) {
            if (t.property != TrackProperty::RotationZ) continue;
            t.staticValue += turn;
            for (Keyframe& k : t.keys) k.value += turn;
        }
    }
    u64 bytes = 0;
    for (const Part& p : set.parts) bytes += static_cast<u64>(p.w) * p.h * 4;
    if (bytes > room / 4 * 3) return Status{Errc::BudgetExceeded, "memoria de imagens do projeto esgotada"};

    // 3) PNG de cada parte numa pasta derivada (a chave é o conteúdo + as âncoras).
    namespace fs = std::filesystem;
    std::error_code error;
    const fs::path base = config_.documentsDirectory.empty() ? fs::temp_directory_path(error) : fs::u8path(config_.documentsDirectory) / "Media";
    if (error) return Status{Errc::IoError, "pasta de mídia indisponível"};
    u64 key = storage::content_hash(px.rgba->data(), px.rgba->size());
    {
        const Anchors a = anchors_of(rigEffect);
        key ^= storage::content_hash(reinterpret_cast<const u8*>(&a), sizeof a) * 1099511628211ull;
        key += static_cast<u64>(traceVersion) * 0x9E3779B97F4A7C15ull;
    }
    char folderName[64];
    std::snprintf(folderName, sizeof folderName, "RIG-%016llx-%ux%u", static_cast<unsigned long long>(key), px.width, px.height);
    const fs::path folder = base / folderName;
    if (!fs::exists(folder, error) && (!fs::create_directories(folder, error) || error))
        return Status{Errc::IoError, "pasta das partes não criada"};
    std::vector<std::string> sources;
    sources.reserve(set.parts.size());
    std::vector<u8> png;
    for (const Part& p : set.parts) {
        char file[32];
        std::snprintf(file, sizeof file, "%02u.png", p.role);
        const auto utf = (folder / file).u8string();
        sources.emplace_back(utf.begin(), utf.end());
        png.clear();
        if (!encode_png(p.rgba.data(), p.w, p.h, true, png).ok()) return Status{Errc::IoError, "png da parte"};
        if (!fileio::write_atomic(sources.back(), png.data(), png.size()).ok()) return Status{Errc::IoError, "png da parte"};
    }
    {
        const auto utf = folder.u8string();
        (void)storage::mark_derived(std::string(utf.begin(), utf.end()));
    }
    gSplitProgress.store(0.95f, std::memory_order_relaxed);

    // 4) Sob o lock: a pré-composição, as camadas e o Controle — um passo de desfazer.
    std::lock_guard<std::mutex> lock(modelMutex_);
    if (!project_ || session != projectSession_ || compId != project_->timeline().current()) return Status{Errc::Cancelled};
    drain_commands_locked();
    auto& timeline = project_->timeline();
    {
        const Composition* comp = timeline.composition(compId);
        const Layer* l = comp ? comp->layer(LayerId::unpack(layerId)) : nullptr;
        if (!l || l->locked || l->kind != LayerKind::Image) return Status{Errc::Cancelled};
        if (comp->layers().count() + 1 >= kMaxLayerCount) return Status{Errc::BudgetExceeded};
    }
    const ParameterRegistry* partParams = effectRegistry_.params(effect_type_id(kFaceRigPartKey));
    if (!partParams) return Status{Errc::NotSupported};
    const std::string title = std::string("Rig \xE2\x80\x94 ") + name;
    u32 compW = 0, compH = 0;
    f64 fps = 30.0;
    FrameIndex duration{0};
    u32 depth = 0;
    {
        const Composition* comp = timeline.composition(compId);
        compW = comp->width();
        compH = comp->height();
        fps = comp->fps();
        duration = comp->duration();
        depth = comp->nesting_depth();
    }
    const CompositionId innerId = timeline.create_composition(title, compW, compH, fps);
    if (!innerId.valid()) return Status{Errc::OutOfMemory};
    // Criar composição pode mover a tabela: os ponteiros vêm depois.
    Composition* inner = timeline.composition(innerId);
    inner->set_duration(duration);
    inner->set_nesting_depth(depth + 1);
    inner->set_transparent_background(true);

    // O Controle fica no centro do rosto (a alça dele no palco cai ali); as
    // partes ficam no mesmo lugar da imagem (posição compensada pelo pai).
    const Rig rig = rig_of(anchors_of(rigEffect), static_cast<f32>(px.width), static_cast<f32>(px.height));
    const Vec2 center = local_point(transform, rig.face);
    const Vec3 nullAnchor{50.0f, 50.0f, 0.0f};
    const Vec2 shift{nullAnchor.x - center.x, nullAnchor.y - center.y};

    const LayerId nullId = inner->add_layer(LayerKind::Null, "Controle do rig");
    Layer* nl = inner->layer(nullId);
    if (!nl) return Status{Errc::OutOfMemory};
    nl->start = start;
    nl->end = end;
    nl->transform.anchor = nullAnchor;
    nl->transform.position = Vec3{center.x, center.y, 0.0f};
    {
        EffectInstance control = rigEffect;
        control.id = nl->alloc_effect_id();
        control.params[kPartsRig].constant.v[0] = 1.0f;
        control.params[kPartsRig].source = ParamSource::Constant;
        // A boca do rig passa a ser a da parte separada: uma boca já aberta no
        // desenho abre pelo meio, na largura dela (não só na linha de cima).
        const bool closedMouth = set.mouth.kind == kMouthLine || set.mouth.kind == kMouthLips;
        for (const Part& p : set.parts) {
            if (p.role != kPartMouth || p.w < 2 || p.h < 2) continue;
            const f32 fw = static_cast<f32>(px.width), fh = static_cast<f32>(px.height);
            f32 cx = static_cast<f32>(p.x0) + 0.5f * static_cast<f32>(p.w), cy = static_cast<f32>(p.y0) + 0.5f * static_cast<f32>(p.h);
            f32 half = 0.5f * static_cast<f32>(p.w);
            // Boca fechada: o eixo é a linha medida entre os lábios.
            if (closedMouth) { cx = set.mouth.center.x; cy = set.mouth.center.y; half = set.mouth.half; }
            control.params[kMouth].constant = ParamValue::vec2(cx / fw, cy / fh);
            control.params[kMouthSize].constant = ParamValue::vec2(half / fw,
                                                                   std::max(0.12f * static_cast<f32>(p.h), 1.0f) / fh);
        }
        for (Track t : rigTracks) {
            t.effectIndex = control.id;
            nl->tracks.add(std::move(t));
        }
        nl->effects.push_back(std::move(control));
    }

    // Imagem com fundo: o personagem mexe DENTRO da moldura dela.
    const bool framed = std::any_of(set.parts.begin(), set.parts.end(), [](const Part& p) { return p.role == kPartBackground; });
    std::vector<LayerId> partIds;
    for (usize k = 0; k < set.parts.size(); ++k) {
        Part& p = set.parts[k];
        Asset asset;
        asset.kind = AssetKind::Image;
        asset.name = part_name(p.role);
        asset.originalFilename = asset.name + ".png";
        asset.sourcePath = store_asset_path(sources[k]);
        asset.video.width = p.w;
        asset.video.height = p.h;
        const AssetId assetId = project_->add_asset(std::move(asset));
        const bool lash = p.role == kPartLashL || p.role == kPartLashR;
        const u32 ink = lash && set.drawing ? ink_of(p) : 0u;
        ImagePixels partPx;
        partPx.width = p.w;
        partPx.height = p.h;
        partPx.rgba = std::move(p.rgba);
        images_[assetId.pack()] = hold_image_locked(std::move(partPx), store_asset_path(sources[k]), false);

        const LayerId lid = inner->add_layer(LayerKind::Image, part_name(p.role));
        Layer* pl = inner->layer(lid);
        if (!pl) return Status{Errc::OutOfMemory};
        pl->source = assetId;
        pl->start = start;
        pl->end = end;
        pl->offset = offset;
        pl->transform = transform;
        // O recorte começa em (x0, y0): o pivô anda junto e a parte fica no lugar.
        pl->transform.anchor = Vec3{transform.anchor.x - static_cast<f32>(p.x0), transform.anchor.y - static_cast<f32>(p.y0), transform.anchor.z};
        pl->transform.position = Vec3{transform.position.x + shift.x, transform.position.y + shift.y, transform.position.z};
        pl->parent = nullId;
        for (Track t : transformTracks) {
            const f32 dv = t.property == TrackProperty::PositionX ? shift.x
                         : t.property == TrackProperty::PositionY ? shift.y
                         : t.property == TrackProperty::AnchorX ? -static_cast<f32>(p.x0)
                         : t.property == TrackProperty::AnchorY ? -static_cast<f32>(p.y0) : 0.0f;
            if (dv != 0.0f) {
                t.staticValue += dv;
                for (Keyframe& key2 : t.keys) key2.value += dv;
            }
            pl->tracks.add(std::move(t));
        }
        EffectInstance pe;
        pe.id = pl->alloc_effect_id();
        pe.type = effect_type_id(kFaceRigPartKey);
        initialize_instance(pe, *partParams);
        pe.params[kPartParamRole].constant.v[0] = static_cast<f32>(p.role);
        pe.params[kPartParamDepth].constant.v[0] = part_default_depth(p.role);
        pe.params[kPartParamController].constant.ref = nullId.pack();
        pe.params[kPartParamOrigin].constant = ParamValue::vec2(static_cast<f32>(p.x0), static_cast<f32>(p.y0));
        pe.params[kPartParamFullSize].constant = ParamValue::vec2(static_cast<f32>(px.width), static_cast<f32>(px.height));
        const bool leftEye = p.role == kPartEyeWhiteL || p.role == kPartIrisL || p.role == kPartLashL;
        const bool rightEye = p.role == kPartEyeWhiteR || p.role == kPartIrisR || p.role == kPartLashR;
        if (leftEye || rightEye) pe.params[kPartParamLid].constant = ParamValue::vec2(set.lid[rightEye ? 1 : 0].x, set.lid[rightEye ? 1 : 0].y);
        if (leftEye || rightEye) put_eye(pe, set.eye[rightEye ? 1 : 0]);
        pe.params[kPartParamFrame].constant = ParamValue::vec2(framed ? 1.0f : 0.0f, framed && upright.turned() ? upright.angle : 0.0f);
        pe.params[kPartParamFrameSize].constant = ParamValue::vec2(imageSize.x, imageSize.y);
        if (lash && set.drawing) pe.params[kPartParamMouthKind].constant = ParamValue::vec2(1.0f, static_cast<f32>(ink));
        if (p.role == kPartMouth) {
            pe.params[kPartParamMouthKind].constant = ParamValue::vec2(static_cast<f32>(set.mouth.kind), set.mouth.thick);
            pe.params[kPartParamMouthLine].constant = ParamValue::vec2(set.mouth.slope, set.mouth.curve);
            put_mouth(pe, set.mouth.cut);
        }
        // Desenho: a boca troca de forma sozinha; o rosto em volta não estica com o sorriso.
        if (p.role == kPartFace && set.drawing && (set.mouth.kind == kMouthLine || set.mouth.cut.ok())) pe.params[kPartParamMouthKind].constant = ParamValue::vec2(1.0f, 0.0f);
        pl->effects.push_back(std::move(pe));
        partIds.push_back(lid);
    }
    // O Controle no topo da pilha (nulo não desenha; fica fácil de achar).
    (void)inner->reorder_layer(nullId, static_cast<u32>(inner->order().size() - 1));
    inner->rebuild_draw_order();

    Composition* comp = timeline.composition(compId);
    if (!comp) return Status{Errc::Cancelled};
    history_.before_mutation(*comp, compId, "separar em partes");
    bump_model_revision_locked();
    const LayerId rigId = comp->add_layer(LayerKind::Composition, title);
    Layer* rl = comp->layer(rigId);
    if (!rl) return Status{Errc::OutOfMemory};
    rl->nested.composition = innerId;
    rl->start = FrameIndex{0};
    rl->end = duration.value > 0 ? duration : FrameIndex{1};
    rl->transform.anchor = Vec3{static_cast<f32>(compW) * 0.5f, static_cast<f32>(compH) * 0.5f, 0.0f};
    rl->transform.position = rl->transform.anchor;
    rl->parent = parent;
    Layer* original = comp->layer(LayerId::unpack(layerId));
    if (original) {
        original->visible = false;
        const i32 at = comp->z_index_of(LayerId::unpack(layerId));
        if (at >= 0) (void)comp->reorder_layer(rigId, static_cast<u32>(at + 1));
    }
    comp->rebuild_draw_order();
    project_->mark_dirty();
    request_render();
    if (controllerOut) *controllerOut = nullId.pack();
    return rigId.pack();
} catch (const std::bad_alloc&) {
    return Status{Errc::OutOfMemory};
}

// =============================================================================
//  Corrigir partes
// =============================================================================

struct Engine::CharacterParts {
    face_rig::PartEditor editor;
    u64 session = 0;
    CompositionId comp{};
    LayerId control{};
    struct Slot { u32 role; LayerId layer; u64 source; };
    std::vector<Slot> slots;
};

namespace {

/// O aurea.rig.part da camada ligado a este Controle, ou nulo.
template <class L>
auto part_effect(L& l, LayerId control) noexcept -> decltype(&l.effects[0]) {
    for (auto& e : l.effects)
        if (e.type == effect_type_id(kFaceRigPartKey) && e.params.size() > kPartParamOrigin && e.params[kPartParamController].constant.ref == control.pack()) return &e;
    return nullptr;
}

} // namespace

Status Engine::character_parts_open(u64 layerId) noexcept try {
    std::lock_guard<std::mutex> guard(characterPartsMutex_);
    characterParts_.reset();
    auto next = std::make_shared<CharacterParts>();
    struct Read { u32 role, x0, y0; std::shared_ptr<const ImagePixels> pixels; };
    std::vector<Read> reads;
    PartSet set;
    Anchors anchors;
    {
        std::lock_guard<std::mutex> lock(modelMutex_);
        drain_commands_locked();
        if (!project_ || !character_rig_locked(layerId, next->comp, next->control)) return Status{Errc::InvalidArgument, "personagem sem partes"};
        next->session = projectSession_;
        const Composition* comp = project_->timeline().composition(next->comp);
        const Layer* control = comp ? comp->layer(next->control) : nullptr;
        if (!control) return Status{Errc::InvalidArgument};
        for (const EffectInstance& e : control->effects)
            if (e.type == effect_type_id(kFaceRigKey) && e.params.size() >= kParamCount) anchors = anchors_of(e);
        for (const LayerId id : comp->order().raw()) {
            const Layer* l = comp->layer(id);
            if (!l || !l->visible || l->kind != LayerKind::Image) continue;
            const EffectInstance* e = part_effect(*l, next->control);
            const auto it = images_.find(l->source.pack());
            if (!e || it == images_.end() || !it->second) continue;
            const auto value = [&](u32 p) { return p < e->params.size() ? e->params[p].constant.as_vec2() : Vec2{}; };
            const u32 role = static_cast<u32>(std::lround(e->params[kPartParamRole].constant.v[0]));
            const Vec2 full = value(kPartParamFullSize), origin = value(kPartParamOrigin);
            if (role >= kPartRoleCount || full.x < 8.0f || full.y < 8.0f || origin.x < 0.0f || origin.y < 0.0f) continue;
            if (std::any_of(next->slots.begin(), next->slots.end(), [&](const CharacterParts::Slot& s) { return s.role == role; })) continue;
            set.width = static_cast<u32>(std::lround(full.x));
            set.height = static_cast<u32>(std::lround(full.y));
            if (role == kPartIrisL || role == kPartEyeWhiteL || role == kPartLashL) set.eye[0] = eye_of(*e);
            if (role == kPartIrisR || role == kPartEyeWhiteR || role == kPartLashR) set.eye[1] = eye_of(*e);
            if (role == kPartIrisL || role == kPartEyeWhiteL) set.lid[0] = value(kPartParamLid);
            if (role == kPartIrisR || role == kPartEyeWhiteR) set.lid[1] = value(kPartParamLid);
            if ((role == kPartLashL || role == kPartLashR) && value(kPartParamMouthKind).x > 0.5f) set.drawing = true;
            if (role == kPartMouth) set.mouth.kind = static_cast<u32>(std::lround(value(kPartParamMouthKind).x));
            reads.push_back(Read{role, static_cast<u32>(std::lround(origin.x)), static_cast<u32>(std::lround(origin.y)), it->second});
            next->slots.push_back(CharacterParts::Slot{role, id, l->source.pack()});
        }
    }
    for (Read& r : reads) {
        const auto px = load_image_pixels(r.pixels);
        if (!px || px->rgba.size() < static_cast<usize>(px->width) * px->height * 4) return Status{Errc::MediaSourceMissing, "parte sem imagem"};
        Part p;
        p.role = r.role;
        p.x0 = r.x0;
        p.y0 = r.y0;
        p.w = px->width;
        p.h = px->height;
        p.rgba = px->rgba;
        set.parts.push_back(std::move(p));
    }
    const Rig rig = rig_of(anchors, static_cast<f32>(set.width), static_cast<f32>(set.height));
    if (!next->editor.open(std::move(set), rig)) return Status{Errc::InvalidArgument, "partes trocadas de tamanho"};
    characterParts_ = std::move(next);
    return OkStatus;
} catch (const std::bad_alloc&) {
    return Status{Errc::OutOfMemory};
}

bool Engine::character_parts_info(u32* out) noexcept {
    std::lock_guard<std::mutex> guard(characterPartsMutex_);
    if (!characterParts_ || !out) return false;
    const face_rig::PartEditor& e = characterParts_->editor;
    out[0] = e.width();
    out[1] = e.height();
    out[2] = e.steps();
    out[3] = e.changed() ? 1u : 0u;
    out[4] = 0;
    for (u32 role = 0; role < kPartRoleCount; ++role) if (e.has(role)) out[4] |= 1u << role;
    return true;
}

bool Engine::character_parts_stroke(f32 x0, f32 y0, f32 x1, f32 y1, f32 radius, u32 role, bool snap, u32 phase) noexcept try {
    std::lock_guard<std::mutex> guard(characterPartsMutex_);
    if (!characterParts_) return false;
    face_rig::PartEditor& e = characterParts_->editor;
    const f32 w = static_cast<f32>(e.width()), h = static_cast<f32>(e.height());
    const f32 r = radius * std::max(w, h);
    const bool did = e.stroke(Vec2{x0 * w, y0 * h}, Vec2{x1 * w, y1 * h}, r, role, snap, phase == 0);
    if (phase == 2) e.lift(r);
    return did || phase == 2;
} catch (const std::bad_alloc&) {
    return false;
}

bool Engine::character_parts_fill(f32 x, f32 y, u32 role) noexcept try {
    std::lock_guard<std::mutex> guard(characterPartsMutex_);
    if (!characterParts_) return false;
    face_rig::PartEditor& e = characterParts_->editor;
    return e.fill(Vec2{x * static_cast<f32>(e.width()), y * static_cast<f32>(e.height())}, role);
} catch (const std::bad_alloc&) {
    return false;
}

bool Engine::character_parts_undo() noexcept {
    std::lock_guard<std::mutex> guard(characterPartsMutex_);
    return characterParts_ && characterParts_->editor.undo();
}

u32 Engine::character_parts_role_at(f32 x, f32 y) noexcept {
    std::lock_guard<std::mutex> guard(characterPartsMutex_);
    if (!characterParts_ || !(x >= 0.0f && x < 1.0f && y >= 0.0f && y < 1.0f)) return face_rig::PartEditor::kErase;
    const face_rig::PartEditor& e = characterParts_->editor;
    return e.role_at(static_cast<i32>(x * static_cast<f32>(e.width())), static_cast<i32>(y * static_cast<f32>(e.height())));
}

bool Engine::character_parts_view(u32 role, u32 width, u32 height, u8* rgba) noexcept try {
    std::lock_guard<std::mutex> guard(characterPartsMutex_);
    if (!characterParts_ || !rgba || !width || !height || width > 8192 || height > 8192) return false;
    characterParts_->editor.view(role, width, height, rgba);
    return true;
} catch (const std::bad_alloc&) {
    return false;
}

void Engine::character_parts_close() noexcept {
    std::lock_guard<std::mutex> guard(characterPartsMutex_);
    characterParts_.reset();
}

Result<u32> Engine::character_parts_apply() noexcept try {
    std::lock_guard<std::mutex> guard(characterPartsMutex_);
    if (!characterParts_) return Status{Errc::InvalidState, "nada aberto"};
    CharacterParts& edit = *characterParts_;
    if (!edit.editor.changed()) return 0u;
    // Trabalha numa cópia: se o disco falhar, o que a pessoa pintou continua ali.
    face_rig::PartEditor work = edit.editor;
    std::vector<u32> touched;
    if (!work.apply(touched)) return 0u;
    const PartSet& set = work.set();
    const auto part_of = [&](u32 role) -> const Part& { return *std::find_if(set.parts.begin(), set.parts.end(), [&](const Part& p) { return p.role == role; }); };

    namespace fs = std::filesystem;
    std::error_code error;
    const fs::path base = config_.documentsDirectory.empty() ? fs::temp_directory_path(error) : fs::u8path(config_.documentsDirectory) / "Media";
    if (error) return Status{Errc::IoError, "pasta de mídia indisponível"};
    u64 key = 0xcbf29ce484222325ull;
    for (const u32 role : touched) {
        const Part& p = part_of(role);
        key = (key ^ storage::content_hash(p.rgba.data(), p.rgba.size())) * 1099511628211ull + (static_cast<u64>(p.x0) << 32 | p.y0) + role;
    }
    char folderName[64];
    std::snprintf(folderName, sizeof folderName, "RIG-%016llx-%ux%u", static_cast<unsigned long long>(key), set.width, set.height);
    const fs::path folder = base / folderName;
    if (!fs::exists(folder, error) && (!fs::create_directories(folder, error) || error)) return Status{Errc::IoError, "pasta das partes não criada"};
    std::vector<std::string> files;
    std::vector<u8> png;
    for (const u32 role : touched) {
        const Part& p = part_of(role);
        char file[32];
        std::snprintf(file, sizeof file, "%02u.png", role);
        const auto utf = (folder / file).u8string();
        files.emplace_back(utf.begin(), utf.end());
        png.clear();
        if (!encode_png(p.rgba.data(), p.w, p.h, true, png).ok() || !fileio::write_atomic(files.back(), png.data(), png.size()).ok())
            return Status{Errc::IoError, "png da parte"};
    }
    {
        const auto utf = folder.u8string();
        (void)storage::mark_derived(std::string(utf.begin(), utf.end()));
    }

    std::lock_guard<std::mutex> lock(modelMutex_);
    if (!project_ || projectSession_ != edit.session) return Status{Errc::Cancelled};
    drain_commands_locked();
    Composition* comp = project_->timeline().composition(edit.comp);
    Layer* control = comp ? comp->layer(edit.control) : nullptr;
    const ParameterRegistry* specs = effectRegistry_.params(effect_type_id(kFaceRigPartKey));
    if (!control || !specs) return Status{Errc::Cancelled};
    for (const CharacterParts::Slot& s : edit.slots) {
        const Layer* l = comp->layer(s.layer);
        if (!l || l->source.pack() != s.source || !part_effect(*l, edit.control)) return Status{Errc::Cancelled, "o personagem mudou"};
    }
    if (comp->layers().count() + touched.size() >= kMaxLayerCount) return Status{Errc::BudgetExceeded};
    history_.before_mutation(*comp, edit.comp, "corrigir partes do personagem");
    bump_model_revision_locked();
    for (usize k = 0; k < touched.size(); ++k) {
        const Part& p = part_of(touched[k]);
        const std::string stored = store_asset_path(files[k]);
        Asset asset;
        asset.kind = AssetKind::Image;
        asset.name = part_name(p.role);
        asset.originalFilename = asset.name + ".png";
        asset.sourcePath = stored;
        asset.video.width = p.w;
        asset.video.height = p.h;
        const AssetId assetId = project_->add_asset(std::move(asset));
        ImagePixels pixels;
        pixels.width = p.w;
        pixels.height = p.h;
        pixels.rgba = p.rgba;
        images_[assetId.pack()] = hold_image_locked(std::move(pixels), stored, false);

        auto slot = std::find_if(edit.slots.begin(), edit.slots.end(), [&](const CharacterParts::Slot& s) { return s.role == p.role; });
        const bool born = slot == edit.slots.end();
        if (born) {
            // Parte nova: no mesmo lugar e tempo das outras, na altura dela da pilha.
            const usize at = static_cast<usize>(&p - set.parts.data());
            LayerId near{};
            bool above = true;
            for (usize q = at; q-- > 0 && !near.valid();)
                for (const auto& s : edit.slots) if (s.role == set.parts[q].role) near = s.layer;
            if (!near.valid()) { near = edit.slots.front().layer; above = false; }
            const LayerId id = comp->add_layer(LayerKind::Image, part_name(p.role));
            Layer* made = comp->layer(id);
            const Layer* like = comp->layer(near);
            if (!made || !like) return Status{Errc::OutOfMemory};
            const EffectInstance* likePart = part_effect(*like, edit.control);
            made->start = like->start;
            made->end = like->end;
            made->offset = like->offset;
            made->transform = like->transform;
            made->parent = like->parent;
            for (u32 t = 0; t < like->tracks.size(); ++t)
                if (static_cast<u16>(like->tracks.at(t).property) <= static_cast<u16>(TrackProperty::SkewY)) made->tracks.add(Track{like->tracks.at(t)});
            EffectInstance e;
            e.id = made->alloc_effect_id();
            e.type = effect_type_id(kFaceRigPartKey);
            initialize_instance(e, *specs);
            e.params[kPartParamRole].constant.v[0] = static_cast<f32>(p.role);
            e.params[kPartParamDepth].constant.v[0] = part_default_depth(p.role);
            e.params[kPartParamController].constant.ref = edit.control.pack();
            for (const u32 same : {kPartParamOrigin, kPartParamFullSize, kPartParamFrame, kPartParamFrameSize})
                if (likePart && same < likePart->params.size()) e.params[same].constant = likePart->params[same].constant;
            made->effects.push_back(std::move(e));
            const i32 z = comp->z_index_of(near);
            if (z >= 0) (void)comp->reorder_layer(id, static_cast<u32>(above ? z + 1 : z));
            edit.slots.push_back(CharacterParts::Slot{p.role, id, 0});
            slot = edit.slots.end() - 1;
        }
        Layer* l = comp->layer(slot->layer);
        EffectInstance* e = l ? part_effect(*l, edit.control) : nullptr;
        if (!e) return Status{Errc::Cancelled};
        // O recorte começa noutro canto: o pivô anda junto e a parte fica no lugar.
        const Vec2 origin = e->params[kPartParamOrigin].constant.as_vec2();
        const f32 dx = origin.x - static_cast<f32>(p.x0), dy = origin.y - static_cast<f32>(p.y0);
        l->transform.anchor.x += dx;
        l->transform.anchor.y += dy;
        for (u32 t = 0; t < l->tracks.size(); ++t) {
            Track& track = l->tracks.at(t);
            const f32 by = track.property == TrackProperty::AnchorX ? dx : track.property == TrackProperty::AnchorY ? dy : 0.0f;
            if (by == 0.0f) continue;
            track.staticValue += by;
            for (Keyframe& q : track.keys) q.value += by;
        }
        l->source = assetId;
        slot->source = assetId.pack();
        e->params[kPartParamOrigin].constant = ParamValue::vec2(static_cast<f32>(p.x0), static_cast<f32>(p.y0));
        if (p.role == kPartMouth && e->params.size() > kPartParamMouthLine) {
            e->params[kPartParamMouthKind].constant = ParamValue::vec2(static_cast<f32>(set.mouth.kind), set.mouth.thick);
            e->params[kPartParamMouthLine].constant = ParamValue::vec2(set.mouth.slope, set.mouth.curve);
            put_mouth(*e, set.mouth.cut);
            const bool closed = set.mouth.kind == kMouthLine || set.mouth.kind == kMouthLips;
            const f32 fw = static_cast<f32>(set.width), fh = static_cast<f32>(set.height);
            const Vec2 c = closed ? set.mouth.center : Vec2{static_cast<f32>(p.x0) + 0.5f * static_cast<f32>(p.w), static_cast<f32>(p.y0) + 0.5f * static_cast<f32>(p.h)};
            for (EffectInstance& rig : control->effects) {
                if (rig.type != effect_type_id(kFaceRigKey) || rig.params.size() < kParamCount) continue;
                rig.params[kMouth].constant = ParamValue::vec2(c.x / fw, c.y / fh);
                rig.params[kMouthSize].constant = ParamValue::vec2((closed ? set.mouth.half : 0.5f * static_cast<f32>(p.w)) / fw, std::max(0.12f * static_cast<f32>(p.h), 1.0f) / fh);
            }
        }
    }
    // A abertura do olho vale para as três peças dele.
    for (const CharacterParts::Slot& s : edit.slots) {
        const bool left = s.role == kPartEyeWhiteL || s.role == kPartIrisL || s.role == kPartLashL, right = s.role == kPartEyeWhiteR || s.role == kPartIrisR || s.role == kPartLashR;
        Layer* l = left || right ? comp->layer(s.layer) : nullptr;
        EffectInstance* e = l ? part_effect(*l, edit.control) : nullptr;
        if (e && e->params.size() > kPartParamLid) e->params[kPartParamLid].constant = ParamValue::vec2(set.lid[right ? 1 : 0].x, set.lid[right ? 1 : 0].y);
        if (e) put_eye(*e, set.eye[right ? 1 : 0]);
    }
    comp->rebuild_draw_order();
    project_->mark_dirty();
    request_render();
    edit.editor = std::move(work);
    return static_cast<u32>(touched.size());
} catch (const std::bad_alloc&) {
    return Status{Errc::OutOfMemory};
}

} // namespace aurea
