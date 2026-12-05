#include <unordered_map>
#include "aurea/timeline/Composition.hpp"
#include "aurea/effects/EffectRegistry.hpp"
#include "aurea/text/TextLayerName.hpp"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <map>
#include "aurea/core/Log.hpp"

#if !defined(NDEBUG)
    #include <cstdio>
    #include <cstdlib>
    #define AUREA_ASSERT(cond)                                                     \
        do {                                                                       \
            if (!(cond)) {                                                         \
                std::fprintf(stderr,                                               \
                    "AUREA_ASSERT falhou: %s (%s:%d)\n", #cond, __FILE__, __LINE__);\
                std::abort();                                                      \
            }                                                                      \
        } while (0)
#else
    #define AUREA_ASSERT(cond) ((void)0)
#endif

namespace aurea {
namespace {

/// Nome padrão por tipo — a UI usa isto como "Vídeo 1", "Texto 2". O sufixo
/// numérico é responsabilidade da UI (que conhece os nomes já em uso); aqui só
/// o substantivo.
const char* default_layer_noun(LayerKind kind) noexcept {
    switch (kind) {
        case LayerKind::Video:          return "Video";
        case LayerKind::Image:          return "Imagem";
        case LayerKind::Audio:          return "Audio";
        case LayerKind::Text:           return "Texto";
        case LayerKind::Shape:          return "Forma";
        case LayerKind::Null:           return "Nulo";
        case LayerKind::Adjustment:     return "Ajuste";
        case LayerKind::Camera:         return "Camera";
        case LayerKind::Light:          return "Luz";
        case LayerKind::Model3D:        return "Modelo 3D";
        case LayerKind::ParticleSystem: return "Particulas";
        case LayerKind::Composition:    return "Composicao";
        case LayerKind::Unknown:        break;
    }
    return "Camada";
}

/// Nome do arquivo para o painel — não é usado aqui, mas mantém a tabela
/// completa para o compilador avisar quando um tipo novo for acrescentado.

} // namespace

FrameIndex Composition::export_duration(bool trimToContent) const noexcept {
    if (!trimToContent) return duration_;
    i64 end = 0;
    for (u32 i = 0; i < order_.size(); ++i) {
        const Layer* l = layer(order_.at(i));
        if (!l || l->end.value <= l->start.value) continue;
        // Control-only layers cannot extend footage. Hidden/muted clips remain
        // part of the timeline range; toggling preview visibility is not a trim.
        switch (l->kind) {
            case LayerKind::Null: case LayerKind::Camera: case LayerKind::Light:
            case LayerKind::Adjustment: case LayerKind::Unknown: continue;
            default: end = std::max(end, l->end.value); break;
        }
    }
    // A background-only composition still has its explicitly configured length.
    return end > 0 ? FrameIndex{std::clamp<i64>(end, 1, duration_.value)} : duration_;
}

void Composition::resize_content(u32 w, u32 h) noexcept {
    if (!w || !h || (w == width_ && h == height_)) return;
    const f32 k = std::min(static_cast<f32>(w) / width_, static_cast<f32>(h) / height_);
    const f32 dx = (static_cast<f32>(w) - width_ * k) * 0.5f;
    const f32 dy = (static_cast<f32>(h) - height_ * k) * 0.5f;
    layers_.for_each([&](LayerId, Layer& l) {
        // Descendants inherit the root's scale; scaling them again compounds it.
        if (l.parent.valid() && layer(l.parent)) return;
        if (l.hasParentBasis) {
            l.parentBasis = Mat4::translation(Vec3{dx, dy, 0}) * Mat4::scale(Vec3{k, k, k}) * l.parentBasis;
            return;
        }
        l.transform.position = Vec3{l.transform.position.x * k + dx,
                                    l.transform.position.y * k + dy, l.transform.position.z * k};
        // Content Z is stored relative to X by layer_world_3d; cameras and
        // lights store an absolute Z scale instead.
        const bool absoluteZ = l.kind == LayerKind::Camera || l.kind == LayerKind::Light;
        l.transform.scale = Vec3{l.transform.scale.x * k, l.transform.scale.y * k,
                                l.transform.scale.z * (absoluteZ ? k : 1.0f)};
        for (u32 i = 0; i < l.tracks.size(); ++i) {
            Track& t = l.tracks.at(i);
            const auto p = t.property;
            if (p != TrackProperty::PositionX && p != TrackProperty::PositionY && p != TrackProperty::PositionZ
                && p != TrackProperty::ScaleX && p != TrackProperty::ScaleY && p != TrackProperty::ScaleZ) continue;
            if (p == TrackProperty::ScaleZ && !absoluteZ) continue;
            const f32 d = p == TrackProperty::PositionX ? dx : p == TrackProperty::PositionY ? dy : 0.0f;
            t.staticValue = t.staticValue * k + d;
            for (Keyframe& key : t.keys) {
                key.value = key.value * k + d;
                key.tangentIn *= k; key.tangentOut *= k;
            }
        }
    });
    layers_.for_each([&](LayerId, Layer& l) {
        if (l.kind == LayerKind::Camera) {
            l.camera.nearPlane *= k; l.camera.farPlane *= k; l.camera.focusDistance *= k;
        }
        if (l.kind == LayerKind::Light) l.light.range *= k;
    });
    set_size(w, h);
    touch();
}

LayerId Composition::add_layer(LayerKind kind, std::string name) {
    if (layers_.count() >= kMaxLayerCount) {
        AUREA_LOG_ERROR("composicao '%s' atingiu o limite de %u camadas",
                        name_.c_str(), kMaxLayerCount);
        return LayerId{};
    }

    Layer layer;
    layer.kind = kind;
    layer.name = std::move(name);
    // A linha magnética nasce ligada quando o modo Edição da composição está
    // ligado: quem monta vídeo longo não quer ligar isso camada por camada. A
    // camada pode discordar depois, no inspetor dela.
    // Com a interface de faixas aberta, quem entra na sequência é a mídia na V1 (abaixo).
    layer.magneticTrack = editMode_ && !editTracksActive_;
    layer.start = FrameIndex{0};
    layer.end = duration_;
    // Um projeto aberto do disco pode trazer linhas com número acima do nosso
    // contador (o do arquivo é outra sessão). Sem este ajuste, um trecho novo
    // cairia numa linha que já existe e o ripple mexeria no vizinho errado.
    layers_.for_each([&](LayerId, const Layer& other) {
        if (other.trackId >= nextTrackId_) nextTrackId_ = other.trackId + 1;
    });
    layer.trackId = nextTrackId_++;

    // LINHA MAGNÉTICA já montada + modo Edição: um trecho novo com FONTE entra
    // ENCOSTADO no fim dessa linha, em vez de abrir uma linha só para ele.
    // É o que CapCut e Premiere fazem ao importar mais um clipe, e é o que faz
    // a sequência ficar lado a lado em vez de virar uma pilha de camadas.
    // Sem modo Edição — ou sem nenhuma linha magnética — cada camada nova abre
    // a linha dela, como sempre foi.
    // Foto também é trecho (0.2.5, interface de Edição): entra na sequência como o vídeo.
    if (editTracksActive_) {
        if (kind == LayerKind::Video || kind == LayerKind::Image || kind == LayerKind::Composition) {
            const u32 v1 = editTracks_.front().id;
            i64 tail = 0;
            layers_.for_each([&](LayerId, const Layer& other) { if (other.trackId == v1) tail = std::max(tail, other.end.value); });
            layer.trackId = v1;
            layer.magneticTrack = true;
            layer.start = FrameIndex{tail};
            layer.end = FrameIndex{tail + duration_.value};
        }
    } else if (editMode_ && (kind == LayerKind::Video || kind == LayerKind::Image || kind == LayerKind::Audio
                      || kind == LayerKind::Composition)) {
        u32 lastTrack = kInvalidIndex;
        i64 trackEnd = 0;
        layers_.for_each([&](LayerId, const Layer& other) {
            if (!other.magneticTrack) return;
            if (lastTrack == kInvalidIndex || other.trackId > lastTrack) { lastTrack = other.trackId; trackEnd = 0; }
            if (other.trackId == lastTrack) trackEnd = std::max(trackEnd, other.end.value);
        });
        if (lastTrack != kInvalidIndex) {
            layer.trackId = lastTrack;
            layer.start = FrameIndex{trackEnd};
            layer.end = FrameIndex{trackEnd + duration_.value};
        }
    }

    return add_layer(std::move(layer));
}

LayerId Composition::add_layer(Layer&& layer) {
    if (layers_.count() >= kMaxLayerCount) return {};
    if (layer.name.empty()) layer.name = default_layer_noun(layer.kind);
    // Appending leaves the draw indices of the preceding layers intact.
    layer.zOrder = layer.drawIndex = order_.size();
    const LayerId id = layers_.create(std::move(layer));
    order_.push_back(id);
    touch();
    return id;
}

LayerId Composition::duplicate_layer(LayerId source, FrameIndex atTime) {
    Layer* src = layers_.get(source);
    if (!src) return LayerId{};

    if (layers_.count() >= kMaxLayerCount) return LayerId{};

    Layer copy = *src;   // cópia profunda: tracks, efeitos, máscaras, texto
    // A single duplicate has no separate clips to own. Group copies and
    // clipboard paste remap both sources when the complete cut is copied.
    copy.cutOutgoing = {};
    copy.cutIncoming = {};
    if (text::follows_source_name(*src)) copy.name = text::text_name_at(*src, atTime);
    else if (src->kind != LayerKind::Text) copy.name += " copia";
    // A duplicate/split is an independent layer, including its timeline row.
    // Reusing the source track made adjacent split clips collapse into one row.
    layers_.for_each([&](LayerId, const Layer& other) {
        if (other.trackId >= nextTrackId_) nextTrackId_ = other.trackId + 1;
    });
    copy.trackId = nextTrackId_++;

    // Duplicar posiciona a cópia logo depois do original, na mesma ordem
    // vertical — é o que o usuário espera ao duplicar no lugar.
    const FrameIndex len = src->duration();
    copy.start = atTime;
    copy.end = FrameIndex{atTime.value + len.value};

    // O parenting aponta para a layer original, não para a cópia: se apontasse
    // para a cópia, a duplicata se moveria sozinha e a original ficaria parada.
    // (O chamador remapeia explicitamente se quiser outro comportamento.)

    const LayerId id = layers_.create(std::move(copy));

    // A cópia entra no FIM da ordem vertical e só então é movida para logo
    // acima do original. `move_to` reposiciona um id que já está na lista — ele
    // não insere. Chamá-lo sem o `push_back` antes deixaria a cópia fora da
    // ordem de desenho: ela existiria na tabela de layers, contaria em
    // `layers().count()`, e nunca seria desenhada nem poderia ser arrastada.
    order_.push_back(id);

    const i32 srcIndex = order_.index_of(source);
    if (srcIndex >= 0) {
        order_.move_to(id, static_cast<u32>(srcIndex) + 1);
    }

    // Invariante: a ordem de desenho contém exatamente as layers vivas. Se esta
    // asserção dispara, alguma operação inseriu ou removeu de um lado só.
    AUREA_ASSERT(order_.size() == layers_.count());

    rebuild_draw_order();
    touch();
    return id;
}

bool Composition::remove_layer(LayerId id) noexcept {
    Layer* l = layers_.get(id);
    if (!l) return false;

    // Filhos que apontavam para esta layer perdem o pai. Deixar o ponteiro
    // pendurado faria a avaliação de transform subir para uma layer morta.
    layers_.for_each([id](LayerId childId, Layer& child) {
        if (child.parent == id) child.parent = LayerId{};
        if (child.cutOutgoing == id) child.cutOutgoing = {};
        if (child.cutIncoming == id) child.cutIncoming = {};
        if (child.camera.lookTarget == id) child.camera.lookTarget = {};
        (void)childId;
    });

    (void)order_.erase(id);
    (void)layers_.destroy(id);
    rebuild_draw_order();
    touch();
    return true;
}

bool Composition::reorder_layer(LayerId id, u32 targetIndex) noexcept {
    if (!layers_.contains(id)) return false;
    if (targetIndex >= order_.size()) return false;
    if (!order_.move_to(id, targetIndex)) return false;
    rebuild_draw_order();
    touch();
    return true;
}

void Composition::rebuild_draw_order() noexcept {
    // A ordem vertical é a ordem do vetor `order_`. zOrder é derivado e existe
    // só para consulta rápida (a UI mostra "camada 3 de 7"). drawIndex é a
    // ordem de desenho: do FUNDO para a FRENTE — a última da lista é a que
    // aparece na frente.
    const u32 n = order_.size();
    for (u32 i = 0; i < n; ++i) {
        Layer* l = layers_.get(order_.at(i));
        if (!l) continue;
        l->zOrder = i;
        l->drawIndex = i;
    }
}

u32 Composition::collect_active(FrameIndex t, std::vector<LayerId>& out) const {
    out.clear();
    const u32 n = order_.size();
    for (u32 i = 0; i < n; ++i) {
        const LayerId id = order_.at(i);
        const Layer* l = layers_.get(id);
        if (!l) continue;
        if (!l->visible) continue;
        if (!l->contains_time(t)) continue;
        out.push_back(id);
    }
    return static_cast<u32>(out.size());
}

bool Composition::can_nest(const Composition& candidate) const noexcept {
    if (&candidate == this) return false;
    // Profundidade máxima: cada nível de aninhamento custa um render target e
    // uma recursão no avaliador. Oito níveis é o teto que mantém o preview
    // dentro do orçamento mesmo num aparelho modesto.
    if (candidate.nestingDepth_ >= kMaxNestingDepth) return false;
    if (nestingDepth_ + candidate.nestingDepth_ + 1 > kMaxNestingDepth) return false;
    return true;
}

namespace {

/// Reescala os tempos de uma track. Keyframes que caem no mesmo frame depois
/// do arredondamento (60 → 24 fps) colapsam no primeiro: dois keys no mesmo
/// instante não têm intervalo entre eles.
void retime_track(Track& t, f64 k, bool scaleValues) noexcept {
    for (Keyframe& key : t.keys) {
        key.time = FrameIndex{static_cast<i64>(std::llround(static_cast<f64>(key.time.value) * k))};
        if (scaleValues) key.value = static_cast<f32>(static_cast<f64>(key.value) * k);
    }
    t.keys.erase(std::unique(t.keys.begin(), t.keys.end(),
                             [](const Keyframe& a, const Keyframe& b) { return a.time.value == b.time.value; }),
                 t.keys.end());
    t.lastIndex = 0;
}

} // namespace

void Composition::retime(f64 fps, const EffectRegistry* effects, bool coverEnds) noexcept {
    const f64 old = fps_;
    set_fps(fps);
    if (old <= 0.0 || fps_ == old) return;
    const f64 k = fps_ / old;
    const auto scale = [k](FrameIndex f) {
        return FrameIndex{static_cast<i64>(std::llround(static_cast<f64>(f.value) * k))};
    };
    // Fim (exclusivo) cobrindo: o quadro f mostra a camada enquanto
    // f/fps < fim/fps antigo, ou seja f < ⌈fim·k⌉ — a mesma conta do número
    // de quadros da exportação (⌈segundos·fps⌉).
    const auto scaleEnd = [&](FrameIndex f) {
        if (!coverEnds) return scale(f);
        return FrameIndex{static_cast<i64>(std::ceil(static_cast<f64>(f.value) * k - 1e-6))};
    };
    duration_ = FrameIndex{std::max<i64>(1, scaleEnd(duration_).value)};
    layers_.for_each([&](LayerId, Layer& l) {
        l.start = scale(l.start);
        l.end = FrameIndex{std::max(l.start.value + 1, scaleEnd(l.end).value)};
        l.offset = scale(l.offset);
        l.fadeIn = scale(l.fadeIn);
        l.fadeOut = scale(l.fadeOut);
        // O remap guarda frames locais nos VALORES também.
        retime_track(l.timeRemap, k, true);
        for (u32 i = 0; i < l.tracks.size(); ++i) retime_track(l.tracks.at(i), k, false);
        // Export retimes the baked animation without editing the saved gesture.
        if (!coverEnds && l.kind == LayerKind::Camera && l.sculptTakes && !l.sculptTakes->empty()) {
            auto takes = std::make_shared<std::vector<MotionSculptTake>>(*l.sculptTakes);
            for (MotionSculptTake& take : *takes) {
                take.options[0] = std::round(take.options[0] * k);
                take.options[1] = std::clamp(std::round(take.options[1] * k), 1.0, 36000.0);
            }
            l.sculptTakes = std::move(takes);
        }
        for (auto& track : l.timeRemapLegacyTracks) retime_track(track, k, false);
        // Shape/mask/mesh keys store their local frames outside TrackSet.
        // Keep the same seconds when copying between projects with different FPS.
        const auto retimePath = [&](auto& keys) {
            for (auto& key : keys) key.frame = scale(FrameIndex{key.frame}).value;
            keys.erase(std::unique(keys.begin(), keys.end(),
                                   [](const auto& a, const auto& b) { return a.frame == b.frame; }), keys.end());
        };
        for (auto& mask : l.masks) { retimePath(mask.pathKeys); mask.cacheKey = 0; }
        for (auto& group : l.shape.vector.groups) for (auto& path : group.paths) retimePath(path.keys);
        for (auto& effect : l.effects) for (auto& mesh : effect.meshes) retimePath(mesh.keys);
        // Marcas da camada (v67): mesmo segundo, duração também.
        for (Marker& m : l.markers) { m.frame = scale(m.frame); m.duration = scale(FrameIndex{m.duration}).value; }
        l.markers.erase(std::unique(l.markers.begin(), l.markers.end(),
                                    [](const Marker& a, const Marker& b) { return a.frame == b.frame; }), l.markers.end());
        // Durações guardadas em QUADROS fora das tracks: mesmos segundos.
        const auto frames = [k](u32 f) { return f ? std::max<u32>(1, static_cast<u32>(std::llround(f * k))) : 0u; };
        l.transitionInFrames = frames(l.transitionInFrames);
        l.transitionOutFrames = frames(l.transitionOutFrames);
        l.cutFrames = frames(l.cutFrames);
        l.cutInFrames = frames(l.cutInFrames);
        l.cutOutFrames = frames(l.cutOutFrames);
        l.echoDelay = static_cast<f32>(l.echoDelay * k);
        l.rgbDelay = static_cast<f32>(l.rgbDelay * k);
        if (effects) {
            for (EffectInstance& effect : l.effects) {
                const ParameterRegistry* specs = effects->params(effect.type);
                if (!specs) continue;
                const u32 count = std::min<u32>(specs->count(), static_cast<u32>(effect.params.size()));
                for (u32 p = 0; p < count; ++p) {
                    const ParamSpec& spec = specs->at(p);
                    const f64 factor = (spec.flags & kParamFrames) ? k : (spec.flags & kParamPerFrame) ? 1.0 / k : 1.0;
                    if (factor == 1.0) continue;
                    const u32 comps = std::max(1u, component_count(spec.type));
                    for (u32 c = 0; c < comps && c < 4; ++c) {
                        effect.params[p].constant.v[c] = static_cast<f32>(effect.params[p].constant.v[c] * factor);
                        if (Track* t = l.tracks.find(TrackProperty::EffectParam, effect.id, param_track_key(p, c)))
                            for (Keyframe& key : t->keys) key.value = static_cast<f32>(key.value * factor);
                    }
                }
            }
        }
        i64 previousCaptionEnd = 0;
        for (auto& caption : l.captions) {
            caption.start = std::max(previousCaptionEnd, scale(FrameIndex{caption.start}).value);
            caption.end = std::max(caption.start + 1, scale(FrameIndex{caption.end}).value);
            previousCaptionEnd = caption.end;
            i64 previousWordStart = caption.start;
            for (auto& word : caption.words) {
                word.start = std::clamp(scale(FrameIndex{word.start}).value, previousWordStart, caption.end - 1);
                word.end = std::clamp(scale(FrameIndex{word.end}).value, word.start + 1, caption.end);
                previousWordStart = word.start;
            }
        }
    });
    // Marcas ficam no mesmo SEGUNDO; duas que caírem no mesmo frame viram uma.
    std::vector<Marker> kept = std::move(markers_);
    markers_.clear();
    for (Marker& m : kept) {
        // Rounding down the duration can otherwise put the last marker exactly
        // at the exclusive end (e.g. frame 59 at 60 fps -> 30 at 30 fps).
        m.frame = FrameIndex{std::clamp<i64>(scale(m.frame).value, 0, duration_.value - 1)};
        m.duration = scale(FrameIndex{m.duration}).value;
        put_marker(std::move(m));
    }
    if (workOut_ > workIn_ && workIn_ >= 0) {
        workIn_ = scale(FrameIndex{workIn_}).value;
        workOut_ = std::max(workIn_ + 1, scaleEnd(FrameIndex{workOut_}).value);
    }
    touch();
}

void Composition::shift_from(FrameIndex from, i64 delta, LayerId except) noexcept {
    if (delta == 0) return;
    layers_.for_each([&](LayerId id, Layer& l) {
        if (id == except || l.locked || l.start.value < from.value) return;
        l.start = FrameIndex{std::max<i64>(0, l.start.value + delta)};
        l.end = FrameIndex{std::max<i64>(l.start.value + 1, l.end.value + delta)};
    });
    for (Marker& m : markers_) {
        if (m.frame.value >= from.value) m.frame = FrameIndex{std::max<i64>(0, m.frame.value + delta)};
    }
    // A negative ripple can move later markers past unchanged earlier ones.
    // put_marker uses lower_bound, so restore ordering before deduplication.
    std::stable_sort(markers_.begin(), markers_.end(),
                     [](const Marker& a, const Marker& b) { return a.frame.value < b.frame.value; });
    // Marcas que caírem no mesmo frame: fica a primeira.
    markers_.erase(std::unique(markers_.begin(), markers_.end(),
                               [](const Marker& a, const Marker& b) { return a.frame.value == b.frame.value; }),
                   markers_.end());
    touch();
}

u32 Composition::new_track_id() noexcept {
    layers_.for_each([&](LayerId, const Layer& other) {
        if (other.trackId >= nextTrackId_) nextTrackId_ = other.trackId + 1;
    });
    return nextTrackId_++;
}

const EditTrack* Composition::edit_track(u32 id) const noexcept {
    if (id == 0) return nullptr;
    for (const EditTrack& t : editTracks_) if (t.id == id) return &t;
    return nullptr;
}

EditTrack* Composition::edit_track(u32 id) noexcept {
    return const_cast<EditTrack*>(static_cast<const Composition*>(this)->edit_track(id));
}

u32 Composition::add_edit_track(bool audio) {
    EditTrack track;
    track.id = new_track_id();
    track.audio = audio;
    auto at = audio ? editTracks_.end() : std::find_if(editTracks_.begin(), editTracks_.end(), [](const EditTrack& t) { return t.audio; });
    editTracks_.insert(at, track);
    return track.id;
}

void Composition::remove_edit_track(u32 id) noexcept {
    editTracks_.erase(std::remove_if(editTracks_.begin(), editTracks_.end(), [&](const EditTrack& t) { return t.id == id; }), editTracks_.end());
}

void Composition::restore_edit_track(u32 id, u32 bits) {
    if (id == 0 || edit_track(id)) return;
    EditTrack track;
    track.id = id;
    track.audio = bits & 1u; track.locked = bits & 2u; track.muted = bits & 4u; track.solo = bits & 8u; track.target = bits & 16u;
    auto at = track.audio ? editTracks_.end() : std::find_if(editTracks_.begin(), editTracks_.end(), [](const EditTrack& t) { return t.audio; });
    editTracks_.insert(at, track);
    if (id >= nextTrackId_) nextTrackId_ = id + 1;
}

bool Composition::arrange_edit_tracks() {
    constexpr u32 kMinPerKind = 3, kMaxPerKind = 32;
    const auto kind_count = [&](bool audio) {
        return static_cast<u32>(std::count_if(editTracks_.begin(), editTracks_.end(), [&](const EditTrack& t) { return t.audio == audio; }));
    };
    const bool migrating = editTracks_.empty();
    bool changed = false;
    editTracksActive_ = true;
    for (const bool audio : {false, true}) {
        while (kind_count(audio) < kMinPerKind) { (void)add_edit_track(audio); changed = true; }
    }
    // A track can contain thousands of disjoint cuts. Keep the union of its
    // occupied half-open intervals so finding room only visits the neighbor.
    std::unordered_map<u32, std::map<i64, i64>> taken;
    const auto fits = [&](u32 track, const Layer& l) {
        const auto found = taken.find(track);
        if (found == taken.end() || l.end.value <= l.start.value) return true;
        const auto& ranges = found->second;
        const auto next = ranges.lower_bound(l.end.value);
        return next == ranges.begin() || std::prev(next)->second <= l.start.value;
    };
    const auto occupy = [&](u32 track, const Layer& l) {
        i64 start = l.start.value, end = l.end.value;
        if (end <= start) return;
        auto& ranges = taken[track];
        auto next = ranges.lower_bound(start);
        if (next != ranges.begin()) {
            const auto prev = std::prev(next);
            if (prev->second >= start) {
                start = prev->first;
                end = std::max(end, prev->second);
                next = ranges.erase(prev);
            }
        }
        while (next != ranges.end() && next->first <= end) {
            end = std::max(end, next->second);
            next = ranges.erase(next);
        }
        ranges.emplace_hint(next, start, end);
    };
    std::vector<LayerId> strays;
    for (u32 i = 0; i < order_.size(); ++i) {
        const LayerId id = order_.at(i);
        const Layer* l = layers_.get(id);
        if (!l) continue;
        const EditTrack* t = edit_track(l->trackId);
        if (t && t->audio == (l->kind == LayerKind::Audio) && fits(t->id, *l)) occupy(t->id, *l);
        else strays.push_back(id);
    }
    std::unordered_map<u32, u32> adopted;
    for (const LayerId id : strays) {
        Layer* l = layers_.get(id);
        const bool audio = l->kind == LayerKind::Audio;
        const u32 oldLine = l->trackId;
        u32 chosen = 0;
        if (oldLine != 0) {
            const auto it = adopted.find(oldLine);
            if (it != adopted.end() && fits(it->second, *l)) chosen = it->second;
        }
        if (!chosen) {
            // V1 e A1 são da sequência principal e do áudio ligado: o resto começa uma
            // acima. Ao migrar, a mídia que couber vai para a V1, a mais funda primeiro.
            const bool main = migrating && (l->kind == LayerKind::Video || l->kind == LayerKind::Image || l->kind == LayerKind::Composition);
            u32 seen = 0;
            for (const EditTrack& t : editTracks_) {
                if (t.audio != audio) continue;
                if (seen++ == 0 && !main) continue;
                if (fits(t.id, *l)) { chosen = t.id; break; }
            }
        }
        if (!chosen) {
            if (kind_count(audio) < kMaxPerKind) chosen = add_edit_track(audio);
            else for (const EditTrack& t : editTracks_) if (t.audio == audio) chosen = t.id;
        }
        l->trackId = chosen;
        occupy(chosen, *l);
        if (oldLine != 0) adopted[oldLine] = chosen;
        changed = true;
    }
    // Ordem de desenho: V1 embaixo, V2 por cima; dentro da faixa, como estava.
    std::unordered_map<u32, u32> rank;
    for (u32 i = 0; i < editTracks_.size(); ++i) rank[editTracks_[i].id] = i;
    std::vector<LayerId> sorted;
    sorted.reserve(order_.size());
    for (u32 i = 0; i < order_.size(); ++i) sorted.push_back(order_.at(i));
    const auto key = [&](LayerId id) {
        const Layer* l = layers_.get(id);
        if (!l || l->kind == LayerKind::Audio) return u32{0};
        const auto it = rank.find(l->trackId);
        return it == rank.end() ? u32{0} : it->second + 1;
    };
    std::vector<LayerId> reordered = sorted;
    std::stable_sort(reordered.begin(), reordered.end(), [&](LayerId a, LayerId b) { return key(a) < key(b); });
    if (reordered != sorted) {
        order_.clear();
        for (const LayerId id : reordered) order_.push_back(id);
        changed = true;
    }
    apply_edit_track_state(true);
    if (changed) { rebuild_draw_order(); touch(); }
    return changed;
}

void Composition::apply_edit_track_state(bool active) noexcept {
    editTracksActive_ = active;
    bool anySolo = false;
    const EditTrack* firstAudio = nullptr;
    for (const EditTrack& t : editTracks_) {
        if (!t.audio) continue;
        if (!firstAudio) firstAudio = &t;
        anySolo = anySolo || t.solo;
    }
    layers_.for_each([&](LayerId id, const Layer& view) {
        bool hidden = false, muted = false;
        if (active) {
            const EditTrack* own = edit_track(view.trackId);
            const EditTrack* lane = view.kind == LayerKind::Audio ? own : edit_track(view.audioTrackId);
            if (view.kind != LayerKind::Audio) {
                hidden = own && own->muted;
                if (!lane || !lane->audio) lane = firstAudio;
            }
            muted = lane && (lane->muted || (anySolo && !lane->solo));
        }
        if (view.trackHidden != hidden || view.trackMuted != muted) {
            Layer* l = layers_.get(id);
            l->trackHidden = hidden;
            l->trackMuted = muted;
        }
    });
}

u32 Composition::track_of(LayerId id) const noexcept {
    const Layer* l = layer(id);
    return l ? l->trackId : kInvalidIndex;
}

void Composition::shift_track(FrameIndex from, i64 delta, u32 track, LayerId except) noexcept {
    if (delta == 0 || track == kInvalidIndex) return;
    // Mesma proteção do ripple global: um trecho TRAVADO não pode ser movido
    // por tabela. Quem chama decide o que fazer (o motor recusa a edição
    // inteira), aqui só não se mexe nele.
    layers_.for_each([&](LayerId id, Layer& l) {
        if (id == except || l.locked || l.trackId != track || l.start.value < from.value) return;
        l.start = FrameIndex{std::max<i64>(0, l.start.value + delta)};
        l.end = FrameIndex{std::max<i64>(l.start.value + 1, l.end.value + delta)};
    });
    touch();
}

i64 Composition::close_gaps_in_track(FrameIndex from, FrameIndex to, u32 track) noexcept {
    if (track == kInvalidIndex) return 0;
    std::vector<std::pair<i64, i64>> busy;
    layers_.for_each([&](LayerId, const Layer& l) {
        if (l.trackId == track) busy.emplace_back(l.start.value, l.end.value);
    });
    if (busy.empty()) return 0;
    std::sort(busy.begin(), busy.end());
    std::vector<std::pair<i64, i64>> merged;
    for (const auto& b : busy) {
        if (!merged.empty() && b.first <= merged.back().second) merged.back().second = std::max(merged.back().second, b.second);
        else merged.push_back(b);
    }
    std::vector<std::pair<i64, i64>> gaps;
    i64 cursor = 0;
    for (const auto& m : merged) {
        const i64 a = std::max(cursor, from.value), b = std::min(m.first, to.value);
        if (b > a) gaps.emplace_back(a, b);
        cursor = std::max(cursor, m.second);
    }
    i64 removed = 0;
    for (auto it = gaps.rbegin(); it != gaps.rend(); ++it) {
        bool anchored = false;
        layers_.for_each([&](LayerId, const Layer& l) {
            if (l.locked && l.trackId == track && l.start.value >= it->second) anchored = true;
        });
        if (anchored) continue;
        shift_track(FrameIndex{it->second}, -(it->second - it->first), track);
        removed += it->second - it->first;
    }
    return removed;
}

i64 Composition::close_gaps(FrameIndex from, FrameIndex to) noexcept {
    // Intervalos ocupados, ordenados e fundidos.
    std::vector<std::pair<i64, i64>> busy;
    layers_.for_each([&](LayerId, const Layer& l) { busy.emplace_back(l.start.value, l.end.value); });
    std::sort(busy.begin(), busy.end());
    std::vector<std::pair<i64, i64>> merged;
    for (const auto& b : busy) {
        if (!merged.empty() && b.first <= merged.back().second) merged.back().second = std::max(merged.back().second, b.second);
        else merged.push_back(b);
    }
    // Buracos dentro de [from, to): antes do 1º ocupado e entre ocupados (não
    // depois do último — ali não há ninguém para puxar).
    std::vector<std::pair<i64, i64>> gaps;
    i64 cursor = 0;
    for (const auto& m : merged) {
        const i64 a = std::max(cursor, from.value), b = std::min(m.first, to.value);
        if (b > a) gaps.emplace_back(a, b);
        cursor = std::max(cursor, m.second);
    }
    i64 removed = 0;
    // Do fim para o começo: cada deslocamento não mexe nos buracos anteriores.
    for (auto it = gaps.rbegin(); it != gaps.rend(); ++it) {
        // Removing a global gap must preserve sync. If a locked layer would
        // have to move, keep this gap; repeated calls remain idempotent.
        bool anchored = false;
        layers_.for_each([&](LayerId, const Layer& l) {
            if (l.locked && l.start.value >= it->second) anchored = true;
        });
        if (anchored) continue;
        shift_from(FrameIndex{it->second}, -(it->second - it->first));
        removed += it->second - it->first;
    }
    return removed;
}

u32 Composition::put_marker(Marker m) {
    auto it = std::lower_bound(markers_.begin(), markers_.end(), m.frame,
                               [](const Marker& a, FrameIndex f) { return a.frame.value < f.value; });
    if (it != markers_.end() && it->frame.value == m.frame.value) {
        *it = std::move(m);
    } else {
        it = markers_.insert(it, std::move(m));
    }
    return static_cast<u32>(it - markers_.begin());
}

bool Composition::remove_marker_at(FrameIndex f) noexcept {
    auto it = std::find_if(markers_.begin(), markers_.end(), [f](const Marker& m) { return m.frame.value == f.value; });
    if (it == markers_.end()) return false;
    markers_.erase(it);
    return true;
}

u32 Composition::remove_markers(u32 kind, FrameIndex from, FrameIndex to) noexcept {
    const usize before = markers_.size();
    markers_.erase(std::remove_if(markers_.begin(), markers_.end(), [&](const Marker& m) {
        return m.kind == kind && m.frame.value >= from.value && m.frame.value < to.value;
    }), markers_.end());
    return static_cast<u32>(before - markers_.size());
}

std::unique_ptr<Composition> Composition::clone() const {
    auto c = std::make_unique<Composition>(name_);
    c->id_ = id_;
    c->width_ = width_;
    c->height_ = height_;
    c->fps_ = fps_;
    c->duration_ = duration_;
    c->background_ = background_;
    c->transparent_ = transparent_;
    c->layers_.copy_from(layers_);
    c->order_ = order_;
    c->activeCamera_ = activeCamera_;
    c->shadows_ = shadows_;
    c->environment_ = environment_;
    c->postProcess_ = postProcess_;
    c->floor_ = floor_;
    c->motionBlur_ = motionBlur_;
    c->scene_ = scene_;
    c->markers_ = markers_;
    c->editMode_ = editMode_;
    c->hideShy_ = hideShy_;   // AE "ocultar tímidas": desfazível como o resto
    c->editTracks_ = editTracks_;
    c->editTracksActive_ = editTracksActive_;
    c->markIn_ = markIn_;
    c->markOut_ = markOut_;
    c->workIn_ = workIn_;     // área de trabalho (v67): desfazível
    c->workOut_ = workOut_;
    c->revision_ = revision_;
    c->formatRevision_ = formatRevision_;
    c->nestingDepth_ = nestingDepth_;
    return c;
}

void Composition::restore_from(const Composition& snapshot) {
    const bool formatChanged = snapshot.width_ != width_ || snapshot.height_ != height_ || snapshot.fps_ != fps_;
    const u64 revision = std::max(revision_, snapshot.revision_) + 1;
    const u64 formatRevision = std::max(formatRevision_, snapshot.formatRevision_) + (formatChanged ? 1 : 0);
    name_ = snapshot.name_;
    width_ = snapshot.width_;
    height_ = snapshot.height_;
    fps_ = snapshot.fps_;
    duration_ = snapshot.duration_;
    background_ = snapshot.background_;
    transparent_ = snapshot.transparent_;
    layers_.copy_from(snapshot.layers_);
    order_ = snapshot.order_;
    activeCamera_ = snapshot.activeCamera_;
    shadows_ = snapshot.shadows_;
    environment_ = snapshot.environment_;
    postProcess_ = snapshot.postProcess_;
    floor_ = snapshot.floor_;
    motionBlur_ = snapshot.motionBlur_;
    scene_ = snapshot.scene_;
    markers_ = snapshot.markers_;
    editMode_ = snapshot.editMode_;
    hideShy_ = snapshot.hideShy_;
    editTracks_ = snapshot.editTracks_;
    editTracksActive_ = snapshot.editTracksActive_;
    markIn_ = snapshot.markIn_;
    markOut_ = snapshot.markOut_;
    workIn_ = snapshot.workIn_;
    workOut_ = snapshot.workOut_;
    nestingDepth_ = snapshot.nestingDepth_;
    revision_ = revision;
    formatRevision_ = formatRevision;
    rebuild_draw_order();
}

// =============================================================================
// Máscara de recorte por camada
// =============================================================================

namespace {
bool clip_visual_kind(LayerKind k) noexcept {
    switch (k) {
        case LayerKind::Video: case LayerKind::Image: case LayerKind::Text: case LayerKind::Shape:
        case LayerKind::Model3D: case LayerKind::ParticleSystem: case LayerKind::Composition:
            return true;
        default:
            return false;   // áudio, null, ajuste, câmera, luz: nada para recortar
    }
}
} // namespace

bool can_be_clip_child(const Layer& l) noexcept { return clip_visual_kind(l.kind) && !l.adjustment; }
bool can_be_clip_base(const Layer& l) noexcept { return clip_visual_kind(l.kind) && !l.adjustment; }

i32 clip_base_index(const Composition& comp, u32 index) noexcept {
    const auto& order = comp.order();
    if (index >= order.size()) return -1;
    const Layer* l = comp.layer(order.at(index));
    if (!l || !l->clipToBelow) return -1;
    for (u32 j = index; j-- > 0;) {
        const Layer* b = comp.layer(order.at(j));
        if (!b) return -1;
        if (!b->clipToBelow) return static_cast<i32>(j);
    }
    return -1;
}

bool can_create_clip(const Composition& comp, u32 index) noexcept {
    const auto& order = comp.order();
    if (index == 0 || index >= order.size()) return false;
    const Layer* l = comp.layer(order.at(index));
    const Layer* below = comp.layer(order.at(index - 1));
    if (!l || !below || l->clipToBelow || !can_be_clip_child(*l)) return false;
    // A de baixo já recortada: a cadeia dela foi validada, a base é boa.
    return below->clipToBelow || can_be_clip_base(*below);
}

void ClipChainState::alias(LayerId copy, LayerId source) {
    if (copy.valid() && source.valid()) aliases.emplace_back(copy.pack(), key(source.pack()));
}

u64 ClipChainState::key(u64 id) const noexcept {
    for (const auto& a : aliases) if (a.first == id) return a.second;
    return id;
}

const ClipChainState::Entry* ClipChainState::find_exact(u64 id) const noexcept {
    const auto it = std::lower_bound(entries.begin(), entries.end(), id,
                                     [](const std::pair<u64, Entry>& e, u64 v) { return e.first < v; });
    return it != entries.end() && it->first == id ? &it->second : nullptr;
}

const ClipChainState::Entry* ClipChainState::find(u64 id) const noexcept { return find_exact(key(id)); }

ClipChainState capture_clip_chains(const Composition& comp) {
    ClipChainState s;
    const auto& order = comp.order();
    s.entries.reserve(order.size());
    u64 base = 0;
    for (u32 i = 0; i < order.size(); ++i) {
        const Layer* l = comp.layer(order.at(i));
        if (!l) continue;
        ClipChainState::Entry e;
        e.index = i;
        if (l->clipToBelow && i > 0) e.base = base;
        else base = order.at(i).pack();
        s.entries.emplace_back(order.at(i).pack(), e);
    }
    std::sort(s.entries.begin(), s.entries.end(),
              [](const auto& a, const auto& b) { return a.first < b.first; });
    return s;
}

u32 enforce_clip_chains(Composition& comp, const ClipChainState* before) noexcept {
    const auto& order = comp.order();
    const u32 n = order.size();
    auto key = [&](u64 id) { return before ? before->key(id) : id; };
    // Quem andou na pilha: a dica da edição ou, sem ela, as camadas fora da
    // maior sequência que manteve a ordem de antes. Camada nova (colada,
    // desagrupada) conta como andada; cópia (duplicar, dividir) não.
    std::vector<u8> moved(before ? n : 0, 0);
    if (before) {
        std::vector<i32> oldIndex(n, -1);
        for (u32 i = 0; i < n; ++i) {
            const u64 id = order.at(i).pack();
            if (before->key(id) != id) continue;                     // cópia: fica onde nasceu
            const ClipChainState::Entry* e = before->find_exact(id);
            if (!e) moved[i] = 1;                                     // nova
            else oldIndex[i] = static_cast<i32>(e->index);
        }
        if (!before->moved.empty()) {
            for (u32 i = 0; i < n; ++i)
                if (std::find(before->moved.begin(), before->moved.end(), order.at(i).pack()) != before->moved.end())
                    moved[i] = 1;
        } else {
            // Maior subsequência crescente dos índices de antes (paciência).
            std::vector<u32> tails, tailAt, prev(n, kInvalidIndex);
            for (u32 i = 0; i < n; ++i) {
                if (oldIndex[i] < 0) continue;
                const auto it = std::lower_bound(tails.begin(), tails.end(), static_cast<u32>(oldIndex[i]));
                const usize k = static_cast<usize>(it - tails.begin());
                if (k > 0) prev[i] = tailAt[k - 1];
                if (it == tails.end()) { tails.push_back(static_cast<u32>(oldIndex[i])); tailAt.push_back(i); }
                else { *it = static_cast<u32>(oldIndex[i]); tailAt[k] = i; }
            }
            std::vector<u8> stable(n, 0);
            for (u32 i = tailAt.empty() ? kInvalidIndex : tailAt.back(); i != kInvalidIndex; i = prev[i]) stable[i] = 1;
            for (u32 i = 0; i < n; ++i) if (oldIndex[i] >= 0 && !stable[i]) moved[i] = 1;
        }
    }
    // A cadeia de uma vizinha recortada continua a mesma de antes (a base
    // dela não mudou)? Então a camada está ao lado de uma cadeia intacta.
    auto intact = [&](u32 j, u64 baseKey) {
        if (j >= n || moved[j]) return false;
        const Layer* m = comp.layer(order.at(j));
        if (!m || !m->clipToBelow) return false;
        const ClipChainState::Entry* w = before->find(order.at(j).pack());
        return w && w->base != 0 && w->base == baseKey;
    };
    u64 base = 0;            // base da cadeia em que a camada atual entraria
    bool baseOk = false;
    bool releasing = false;  // cadeia inválida: as recortadas seguidas acima também saem
    u32 changed = 0;
    for (u32 i = 0; i < n; ++i) {
        const LayerId id = order.at(i);
        Layer* l = comp.layer(id);
        if (!l) continue;
        bool clip = l->clipToBelow;
        if (clip) {
            const bool valid = i > 0 && !releasing && baseOk && can_be_clip_child(*l);
            bool keep = valid;
            if (keep && before) {
                const ClipChainState::Entry* was = before->find(id.pack());
                const u64 baseKey = key(base);
                if (was && was->base != 0 && was->base == baseKey) {
                    // mesma cadeia de antes (reordenada por dentro, ou intacta)
                } else if (!was) {
                    // nova: entrou junto com a camada de baixo (colar ou
                    // desagrupar um bloco) ou caiu ao lado de uma cadeia
                    keep = !before->find(order.at(i - 1).pack()) || intact(i - 1, baseKey) || intact(i + 1, baseKey);
                } else if (moved[i]) {
                    // saiu de perto da cadeia dela: fica só se caiu ao lado de
                    // uma cadeia intacta (e entra nela)
                    keep = intact(i - 1, baseKey) || intact(i + 1, baseKey);
                } else {
                    // ficou no lugar e a base mudou: base APAGADA (ou levada
                    // para um grupo) = recorta pela que ficou embaixo; base que
                    // andou para longe = a cadeia solta
                    keep = was->base != 0 && !comp.layer(LayerId::unpack(was->base));
                }
            }
            if (!keep) {
                clip = false;
                // Base que não pode ser base (ou recortada inválida): a cadeia
                // acima também solta. No fundo da pilha ela vira a nova base.
                releasing = !valid && i > 0;
            }
        } else {
            releasing = false;
            // Camada normal que entrou no MEIO de uma cadeia: vira parte dela.
            // (Não vale para a base da vizinha de cima, nem para a cópia dela.)
            if (before && moved[i] && i > 0 && i + 1 < n && !moved[i + 1] && baseOk && can_be_clip_child(*l)) {
                const Layer* above = comp.layer(order.at(i + 1));
                const ClipChainState::Entry* w = above && above->clipToBelow ? before->find(order.at(i + 1).pack()) : nullptr;
                if (w && w->base != 0 && w->base == key(base) && w->base != key(id.pack())) clip = true;
            }
        }
        if (clip != l->clipToBelow) {
            l->clipToBelow = clip;
            ++changed;
        }
        if (!clip) {
            base = id.pack();
            baseOk = can_be_clip_base(*l);
        }
    }
    if (changed) comp.touch();
    return changed;
}

} // namespace aurea
