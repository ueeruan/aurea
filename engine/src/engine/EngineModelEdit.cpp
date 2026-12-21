// =============================================================================
//  "Model Edit by Aurea" (aba Modelos) e AureaEdita (botão do editor), 20/12/2026.
//
//  O estilo medido da edit do Paquetá no avião (autoedit/ModelEdit.hpp) posto
//  nos clipes e nas batidas da composição atual:
//   - cada clipe vira uma ou mais VOLTAS de 4 batidas: remapeamento de tempo
//     com a rampa do molde (rápido na batida, lento no resto), zoom alternando
//     por batida, chicote horizontal com borrão e queda de exposição no corte;
//   - Motion Tile (o chicote não mostra borda), o look medido (LUT viva e
//     apagada, alternando por volta), exposição, borrão H/V e, se pedido, o
//     AureaEnchance; mistura de quadros por movimento de pixels;
//   - RGB no tempo numa camada de ajuste por cima (na camada de vídeo ele só
//     mexe na fonte; aqui pega o chicote, como na edit).
//  Modo "arrange" (Modelos): os clipes importados viram as voltas em ciclo, a
//  partir das batidas da música. Sem ele (AureaEdita): os clipes como quem
//  edita pôs, cortes puxados para a batida.
//  Tudo pelos mesmos comandos da interface; um passo de desfazer (merge_undo).
// =============================================================================
#include "aurea/Engine.hpp"
#include "aurea/autoedit/ModelEdit.hpp"
#include "aurea/effects/EffectRegistry.hpp"
#include "aurea/project/Presets.hpp"
#include "aurea/hyper/Hyper.hpp"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <functional>
#include <mutex>

namespace aurea {

namespace {
namespace mdl = autoedit::model;

const json::Value* mfield(const json::Value& v, const char* key) { return v.is_object() ? v.get(key) : nullptr; }
f64 mnum(const json::Value* v, f64 def) { return v && v->is_number() && std::isfinite(v->number) ? v->number : def; }
bool mbool(const json::Value* v, bool def) { return v && v->type == json::Value::Type::Bool ? v->boolean : def; }

std::string model_error(const char* code, const std::string& message) {
    json::Writer w;
    w.begin_object().key("ok").value(false).key("error").value(code).key("message").value(message).end_object();
    return w.str();
}

/// Os efeitos que o estilo põe, na ordem (para achar e tirar numa nova aplicação).
constexpr const char* kStyleChain[] = {effect_keys::kMotionTile, effect_keys::kCubeLut, effect_keys::kExposure,
                                        effect_keys::kGaussianBlur, effect_keys::kGaussianBlur};

struct ClipInfo {
    u64 id = 0;
    i64 start = 0, end = 0;
    f64 sourceIn = 0, sourceLast = 0;
    f32 width = 0, height = 0;
};

} // namespace

std::string Engine::model_edit(const std::string& requestJson) noexcept {
    json::Value req;
    if (requestJson.size() > 1024 * 1024 || !json::parse(requestJson, req) || !req.is_object())
        return model_error("request", "pedido invalido");
    const bool arrange = mbool(mfield(req, "arrange"), false);
    const bool enchance = mbool(mfield(req, "enchance"), false);
    const bool motionTile = mbool(mfield(req, "motionTile"), true);
    const bool rgbTime = mbool(mfield(req, "rgbTime"), true);
    const bool muteClips = mbool(mfield(req, "muteClips"), false);
    const u32 wantBlocks = static_cast<u32>(std::clamp(mnum(mfield(req, "blocks"), 4.0), 1.0, 64.0));

    // --- 1. Retrato da composição ------------------------------------------------
    std::vector<ClipInfo> clips;
    std::vector<f64> marks;
    u64 audioLayer = 0;
    f64 fps = 30;
    u32 W = 0, H = 0;
    i64 duration = 0;
    CompositionId compId;
    auto read_state = [&]() -> std::string {
        clips.clear();
        marks.clear();
        std::lock_guard<std::mutex> lock(modelMutex_);
        drain_commands_locked();
        Composition* comp = project_ ? current_composition() : nullptr;
        if (!comp) return "nenhum projeto aberto";
        compId = project_->timeline().current();
        fps = comp->fps() > 0 ? comp->fps() : 30.0;
        W = comp->width();
        H = comp->height();
        duration = comp->duration().value;
        for (const Marker& m : comp->markers()) marks.push_back(static_cast<f64>(m.frame.value));
        comp->layers().for_each([&](LayerId id, const Layer& l) {
            if (!l.visible || l.locked) return;
            if (l.kind == LayerKind::Audio && !audioLayer) audioLayer = id.pack();
            if (l.kind != LayerKind::Video) return;
            const Asset* a = project_->asset(l.source);
            if (!a || !a->video.width || !a->video.height) return;
            ClipInfo c;
            c.id = id.pack();
            c.start = l.start.value;
            c.end = l.end.value;
            c.sourceIn = std::max(0.0, l.source_frame_f(static_cast<f64>(l.start.value)));
            c.sourceLast = a->duration.value > 0 && a->timebaseFps > 0
                               ? std::max(0.0, static_cast<f64>(a->duration.value) * fps / a->timebaseFps - 1.0)
                               : 1e9;
            c.width = static_cast<f32>(a->video.width);
            c.height = static_cast<f32>(a->video.height);
            clips.push_back(c);
        });
        std::sort(clips.begin(), clips.end(), [](const ClipInfo& a, const ClipInfo& b) {
            return a.start != b.start ? a.start < b.start : a.id < b.id;
        });
        return {};
    };
    if (std::string e = read_state(); !e.empty()) return model_error("project", e);
    if (clips.empty()) return model_error("clips", "nenhum clipe de video na composicao");

    // Um passo de desfazer: as centenas de chaves num grupo só do histórico
    // (merge_undo não serve: o orçamento do histórico corta as entradas antigas).
    { std::lock_guard<std::mutex> lock(modelMutex_); history_.begin_group("AureaEdita"); }
    struct Defer { std::function<void()> f; ~Defer() { f(); } } closeGroup{[this] {
        std::lock_guard<std::mutex> lock(modelMutex_);
        history_.end_group();
    }};
    f64 bpm = 0;
    // Modelos: sem batidas marcadas, a música diz onde estão.
    if (marks.size() < 8 && audioLayer) {
        if (detect_beats(audioLayer, &bpm).ok()) (void)read_state();
    }

    // --- 2. As voltas -------------------------------------------------------------
    std::vector<mdl::Block> blocks;
    if (arrange) {
        const f64 from = marks.empty() ? 0.0 : std::max(0.0, *std::min_element(marks.begin(), marks.end()));
        const f64 period = fps * 60.0 / mdl::kDefaultBpm;
        const f64 to = from + (wantBlocks * mdl::kBeatsPerBlock + 2) * period * 2;
        const std::vector<f64> grid = mdl::beat_grid(marks, from, to, fps);
        blocks = mdl::arrange_blocks(static_cast<u32>(clips.size()), grid, wantBlocks);
    } else {
        std::vector<mdl::Placed> placed;
        for (const ClipInfo& c : clips) placed.push_back({static_cast<f64>(c.start), static_cast<f64>(c.end)});
        const std::vector<f64> grid = mdl::beat_grid(marks, static_cast<f64>(clips.front().start),
                                                     static_cast<f64>(clips.back().end), fps);
        blocks = mdl::placed_blocks(placed, grid);
    }
    if (blocks.empty()) return model_error("beats", "nao deu para montar as voltas com essas batidas");

    // --- 3. Uma camada por volta ---------------------------------------------------
    auto apply = [&](const Command& c, const char* text = nullptr) { return apply_command(c, text).ok(); };
    auto layer_of = [&](u64 id) { return LayerId::unpack(id); };
    std::vector<u64> layerOf(blocks.size(), 0);
    std::vector<bool> used(clips.size(), false);
    for (usize b = 0; b < blocks.size(); ++b) {
        const u32 ci = blocks[b].clip;
        if (!arrange || !used[ci]) {
            layerOf[b] = clips[ci].id;
            used[ci] = true;
            continue;
        }
        // O mesmo clipe de novo (loop da edit original): uma cópia da camada.
        Command dup;
        dup.type = CommandType::LayerDuplicate;
        dup.layer_ref.layer = layer_of(clips[ci].id);
        if (!apply(dup)) return model_error("layer", "nao deu para repetir o clipe");
        std::lock_guard<std::mutex> lock(modelMutex_);
        layerOf[b] = selection_.empty() ? 0 : selection_.back();
        if (!layerOf[b]) return model_error("layer", "nao deu para repetir o clipe");
    }
    auto fx_param = [&](const char* key, const char* id) -> u32 {
        const ParameterRegistry* reg = effectRegistry_.params(effectRegistry_.find_key(key));
        return reg ? reg->find(id) : kInvalidIndex;
    };
    auto add_fx = [&](u64 layer, const char* key) -> u32 {
        Command c;
        c.type = CommandType::EffectAdd;
        c.effect_add.layer = layer_of(layer);
        c.effect_add.effectType = effectRegistry_.find_key(key);
        c.effect_add.index = kInvalidIndex;
        if (!apply(c)) return kInvalidIndex;
        std::lock_guard<std::mutex> lock(modelMutex_);
        Composition* comp = project_ ? current_composition() : nullptr;
        const Layer* l = comp ? comp->layer(layer_of(layer)) : nullptr;
        return l && !l->effects.empty() ? l->effects.back().id : kInvalidIndex;
    };
    auto set_fx = [&](u64 layer, u32 fx, const char* key, const char* id, f32 v) {
        const u32 pi = fx_param(key, id);
        if (fx == kInvalidIndex || pi == kInvalidIndex) return false;
        Command c;
        c.type = CommandType::EffectSetParam;
        c.effect_param.layer = layer_of(layer);
        c.effect_param.effect = EffectId{fx, 0};
        c.effect_param.paramIndex = pi;
        c.effect_param.value = v;
        return apply(c);
    };
    auto put_keys = [&](const TrackRef& ref, const std::vector<mdl::Key>& keys) {
        for (const mdl::Key& k : keys) {
            Command c;
            c.type = CommandType::KeyframeInsert;
            c.keyframe.track = ref;
            c.keyframe.time = FrameIndex{k.frame};
            c.keyframe.value = static_cast<f32>(k.value);
            c.keyframe.onlyIfChanged = 0;
            if (!apply(c)) return false;
            Command i;
            i.type = CommandType::KeyframeSetInterpolation;
            i.keyframe_interp.track = ref;
            i.keyframe_interp.time = FrameIndex{k.frame};
            i.keyframe_interp.interp = Interpolation::Linear;
            i.keyframe_interp.power = 1;
            i.keyframe_interp.linkAxes = 0;
            i.keyframe_interp.bx1 = 0.33f; i.keyframe_interp.by1 = 0.f;
            i.keyframe_interp.bx2 = 0.67f; i.keyframe_interp.by2 = 1.f;
            if (!apply(i)) return false;
        }
        return true;
    };
    auto fx_keys = [&](u64 layer, u32 fx, const char* key, const char* id, const std::vector<mdl::Key>& keys) {
        const u32 pi = fx_param(key, id);
        if (fx == kInvalidIndex || pi == kInvalidIndex) return false;
        TrackRef ref;
        ref.layer = layer_of(layer);
        ref.property = TrackProperty::EffectParam;
        ref.effectIndex = fx;
        ref.effectParamIndex = param_track_key(pi, 0);
        return put_keys(ref, keys);
    };

    // Os looks medidos, gravados uma vez nos documentos (vão junto no pacote).
    std::string lutPath[2];
    {
        namespace fs = std::filesystem;
        std::string base = config_.documentsDirectory.empty() ? config_.cacheDirectory : config_.documentsDirectory;
        std::error_code ec;
        if (base.empty()) base = fs::temp_directory_path(ec).string();
        const fs::path dir = fs::u8path(base) / "luts";
        fs::create_directories(dir, ec);
        for (int v = 0; v < 2; ++v) {
            const fs::path p = dir / (v == 0 ? "model_edit_aurea_viva.cube" : "model_edit_aurea_apagada.cube");
            const std::string text = mdl::look_cube(v == 0);
            std::error_code e2;
            if (!fs::exists(p, e2) || fs::file_size(p, e2) != text.size()) {
                std::ofstream o(p, std::ios::binary | std::ios::trunc);
                o.write(text.data(), static_cast<std::streamsize>(text.size()));
            }
            const auto u8 = p.u8string();
            lutPath[v].assign(reinterpret_cast<const char*>(u8.data()), u8.size());
        }
    }

    // Tira o que uma aplicação anterior deixou: chaves de transformação e a
    // cadeia de efeitos do estilo (o resto do que a pessoa pôs fica).
    auto clear_layer = [&](u64 layer) {
        std::vector<Command> cmds;
        {
            std::lock_guard<std::mutex> lock(modelMutex_);
            Composition* comp = project_ ? current_composition() : nullptr;
            const Layer* l = comp ? comp->layer(layer_of(layer)) : nullptr;
            if (!l) return;
            for (TrackProperty p : {TrackProperty::PositionX, TrackProperty::PositionY, TrackProperty::ScaleX,
                                    TrackProperty::ScaleY, TrackProperty::RotationZ}) {
                const Track* t = l->tracks.find(p, 0, 0);
                if (!t) continue;
                for (const Keyframe& k : t->keys) {
                    Command c;
                    c.type = CommandType::KeyframeDelete;
                    c.keyframe.track.layer = layer_of(layer);
                    c.keyframe.track.property = p;
                    c.keyframe.time = k.time;
                    cmds.push_back(c);
                }
            }
            const u32 chain = static_cast<u32>(std::size(kStyleChain));
            const EffectTypeId enchanceType = effectRegistry_.find_key(hyper::effect_keys::kHyperEnchance);
            for (usize i = 0; i + chain <= l->effects.size(); ++i) {
                bool match = true;
                for (u32 j = 0; j < chain && match; ++j)
                    match = l->effects[i + j].type == effectRegistry_.find_key(kStyleChain[j]);
                if (!match) continue;
                usize first = i;
                if (first > 0 && l->effects[first - 1].type == enchanceType) --first;
                for (usize j = first; j < i + chain; ++j) {
                    Command c;
                    c.type = CommandType::EffectRemove;
                    c.effect_ref.layer = layer_of(layer);
                    c.effect_ref.effect = EffectId{l->effects[j].id, 0};
                    cmds.push_back(c);
                }
                break;
            }
        }
        for (const Command& c : cmds) (void)apply(c);
    };

    // Agrupa as voltas por camada (AureaEdita: várias voltas na mesma camada).
    struct Run { u64 layer; std::vector<usize> blocks; };
    std::vector<Run> runs;
    for (usize b = 0; b < blocks.size(); ++b) {
        if (!runs.empty() && runs.back().layer == layerOf[b]) runs.back().blocks.push_back(b);
        else runs.push_back({layerOf[b], {b}});
    }

    std::vector<mdl::Key> rgbKeys;
    i64 lastEnd = 0;
    for (const Run& run : runs) {
        const u64 layer = run.layer;
        const ClipInfo& clip = clips[blocks[run.blocks.front()].clip];
        const i64 a = static_cast<i64>(std::llround(blocks[run.blocks.front()].start));
        const i64 z = static_cast<i64>(std::llround(blocks[run.blocks.back()].end));
        if (z <= a) continue;
        lastEnd = std::max(lastEnd, z);
        clear_layer(layer);

        Command range;
        range.type = CommandType::LayerSetTimeRange;
        range.layer_range.layer = layer_of(layer);
        range.layer_range.start = FrameIndex{a};
        range.layer_range.end = FrameIndex{z};
        range.layer_range.offset = FrameIndex{a};
        range.layer_range.setOffset = 1;
        if (!apply(range)) return model_error("layer", "nao deu para posicionar o clipe");
        if (muteClips) {
            Command m;
            m.type = CommandType::AudioSetMuted;
            m.audio_flag.layer = layer_of(layer);
            m.audio_flag.flag = true;
            (void)apply(m);
        }

        // Tempo: a curva do molde, volta a volta (a fonte segue de uma para a outra).
        if (!set_time_remap(layer, true)) return model_error("layer", "remapear o tempo falhou");
        std::vector<f32> q(5 + 7 * 8192);
        std::vector<i64> stale;
        {
            const u32 n = query_time_remap(layer, q.data(), static_cast<u32>(q.size()));
            for (u32 w = 5; w + 7 <= n; w += 7) stale.push_back(static_cast<i64>(q[w]));
        }
        std::vector<mdl::Key> remap;
        f64 src = clip.sourceIn;
        for (usize bi : run.blocks) {
            const mdl::Block& blk = blocks[bi];
            if (blk.loopSource) src = clip.sourceIn;
            const std::vector<f64> curve = mdl::source_curve(blk, src, clip.sourceLast);
            const i64 b0 = static_cast<i64>(std::llround(blk.start));
            for (usize i = 0; i < curve.size(); ++i) remap.push_back({b0 + static_cast<i64>(i), curve[i]});
            if (!curve.empty()) src = std::min(clip.sourceLast, curve.back() + 0.5);
        }
        remap = mdl::simplify(remap, 0.15);
        std::vector<i64> mine;
        for (const mdl::Key& k : remap) {
            if (!set_time_remap_value(layer, k.frame, static_cast<f32>(k.value)))
                return model_error("layer", "tempo do clipe falhou");
            mine.push_back(k.frame);
        }
        for (i64 old : stale) {
            if (std::find(mine.begin(), mine.end(), old) != mine.end()) continue;
            const u32 n = query_time_remap(layer, q.data(), static_cast<u32>(q.size()));
            for (u32 w = 5, k = 0; w + 7 <= n; w += 7, ++k)
                if (static_cast<i64>(q[w]) == old) { (void)remove_time_remap_key(layer, k); break; }
        }
        (void)set_frame_blend(layer, 2);

        // Transformação e efeitos, quadro a quadro, enxugados.
        const f32 cover = std::max(static_cast<f32>(W) / clip.width, static_cast<f32>(H) / clip.height);
        std::vector<mdl::Key> px, py, sc, rot, hb, vb, ex;
        for (usize bi : run.blocks) {
            const mdl::Block& blk = blocks[bi];
            const i64 b0 = static_cast<i64>(std::llround(blk.start)), b1 = static_cast<i64>(std::llround(blk.end));
            for (i64 f = b0; f < b1; ++f) {
                const mdl::Sample s = mdl::sample(blk, static_cast<f64>(f));
                const f64 k = cover * s.zoom;
                px.push_back({f, W * 0.5 + s.offsetX * W});
                py.push_back({f, H * 0.5 + s.offsetY * W});
                sc.push_back({f, k});
                rot.push_back({f, s.rotation});
                const f64 toLayer = 3.0 / std::sqrt(12.0) / std::max(0.05, k);
                hb.push_back({f, std::min(500.0, s.blurH * W * toLayer)});
                vb.push_back({f, std::min(500.0, s.blurV * W * toLayer)});
                ex.push_back({f, s.exposure});
                if (rgbTime) rgbKeys.push_back({f, s.rgb});
            }
        }
        Command t;
        t.type = CommandType::LayerSetTransform;
        t.transform.layer = layer_of(layer);
        t.transform.x = static_cast<f32>(px.front().value);
        t.transform.y = static_cast<f32>(py.front().value);
        t.transform.sx = t.transform.sy = static_cast<f32>(sc.front().value);
        t.transform.sz = 1;
        t.transform.rz = static_cast<f32>(rot.front().value);
        t.transform.ax = clip.width * 0.5f;
        t.transform.ay = clip.height * 0.5f;
        t.transform.opacity = 1;
        if (!apply(t)) return model_error("layer", "transformacao falhou");
        auto track = [&](TrackProperty p) {
            TrackRef r;
            r.layer = layer_of(layer);
            r.property = p;
            return r;
        };
        const std::vector<mdl::Key> scs = mdl::simplify(sc, 0.002);
        if (!put_keys(track(TrackProperty::PositionX), mdl::simplify(px, 0.5)) ||
            !put_keys(track(TrackProperty::PositionY), mdl::simplify(py, 0.5)) ||
            !put_keys(track(TrackProperty::ScaleX), scs) || !put_keys(track(TrackProperty::ScaleY), scs) ||
            !put_keys(track(TrackProperty::RotationZ), mdl::simplify(rot, 0.05)))
            return model_error("layer", "chaves de movimento falharam");

        if (enchance) {
            const u32 fx = add_fx(layer, hyper::effect_keys::kHyperEnchance);
            (void)set_fx(layer, fx, hyper::effect_keys::kHyperEnchance, "amount", 100);
            (void)set_fx(layer, fx, hyper::effect_keys::kHyperEnchance, "detail", 100);
            (void)set_fx(layer, fx, hyper::effect_keys::kHyperEnchance, "look", 0);
            (void)set_fx(layer, fx, hyper::effect_keys::kHyperEnchance, "grain", 0);
        }
        if (motionTile) {
            const u32 fx = add_fx(layer, effect_keys::kMotionTile);
            (void)set_fx(layer, fx, effect_keys::kMotionTile, "output_width", 160);
            (void)set_fx(layer, fx, effect_keys::kMotionTile, "output_height", 160);
            (void)set_fx(layer, fx, effect_keys::kMotionTile, "mirror_edges", 1);
        }
        {
            const u32 fx = add_fx(layer, effect_keys::kCubeLut);
            const bool vivid = mdl::vivid_look(blocks[run.blocks.front()].index);
            if (fx != kInvalidIndex) (void)import_color_lut(layer, fx, lutPath[vivid ? 0 : 1].c_str());
        }
        {
            const u32 fx = add_fx(layer, effect_keys::kExposure);
            (void)fx_keys(layer, fx, effect_keys::kExposure, "exposure", mdl::simplify(ex, 0.01));
        }
        for (int dim = 1; dim <= 2; ++dim) {
            const u32 fx = add_fx(layer, effect_keys::kGaussianBlur);
            (void)set_fx(layer, fx, effect_keys::kGaussianBlur, "dimensions", static_cast<f32>(dim));
            (void)set_fx(layer, fx, effect_keys::kGaussianBlur, "repeat_edges", 1);
            (void)fx_keys(layer, fx, effect_keys::kGaussianBlur, "blurriness", mdl::simplify(dim == 1 ? hb : vb, 0.2));
        }
    }

    // RGB no tempo por cima de tudo, só se alguma volta pede.
    const bool anyRgb = std::any_of(rgbKeys.begin(), rgbKeys.end(), [](const mdl::Key& k) { return k.value > 0.5; });
    if (rgbTime && anyRgb) {
        const auto adj = add_effect_adjustment_layer("RGB no tempo", effect_keys::kTimeWarpRgb, false);
        if (adj.ok()) {
            const u64 layer = *adj;
            const i64 a = static_cast<i64>(std::llround(blocks.front().start));
            Command range;
            range.type = CommandType::LayerSetTimeRange;
            range.layer_range.layer = layer_of(layer);
            range.layer_range.start = FrameIndex{a};
            range.layer_range.end = FrameIndex{lastEnd};
            range.layer_range.offset = FrameIndex{a};
            range.layer_range.setOffset = 1;
            (void)apply(range);
            u32 fx = kInvalidIndex;
            {
                std::lock_guard<std::mutex> lock(modelMutex_);
                Composition* comp = project_ ? current_composition() : nullptr;
                const Layer* l = comp ? comp->layer(layer_of(layer)) : nullptr;
                const EffectTypeId type = effectRegistry_.find_key(effect_keys::kTimeWarpRgb);
                if (l) for (const EffectInstance& e : l->effects) if (e.type == type) { fx = e.id; break; }
            }
            // O chicote desacelera no fim: o vermelho vem de mais longe que o azul.
            (void)set_fx(layer, fx, effect_keys::kTimeWarpRgb, "red_offset", 1.6f);
            (void)set_fx(layer, fx, effect_keys::kTimeWarpRgb, "green_offset", 0.f);
            (void)set_fx(layer, fx, effect_keys::kTimeWarpRgb, "blue_offset", -0.45f);
            (void)set_fx(layer, fx, effect_keys::kTimeWarpRgb, "units", 0.f);
            (void)fx_keys(layer, fx, effect_keys::kTimeWarpRgb, "blend", mdl::simplify(rgbKeys, 0.5));
        }
    }

    if (arrange && lastEnd > 0) {
        Command dur;
        dur.type = CommandType::CompositionSetDuration;
        dur.comp_duration.comp = compId;
        dur.comp_duration.duration = FrameIndex{lastEnd};
        (void)apply(dur);
    }

    json::Writer w;
    w.begin_object()
        .key("ok").value(true)
        .key("blocks").value(static_cast<f64>(blocks.size()))
        .key("clips").value(static_cast<f64>(clips.size()))
        .key("bpm").value(bpm)
        .key("end").value(static_cast<f64>(lastEnd))
        .end_object();
    return w.str();
}

} // namespace aurea
