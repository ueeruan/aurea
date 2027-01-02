// =============================================================================
//  Aurea / engine / EngineAudioClean.cpp
//
//  "Remover ruído", "Melhorar voz" e "Separar voz e música" (audio/AudioClean.hpp).
//  As interfaces só chamam.
//
//  O som limpo é um WAV na MESMA régua de tempo da fonte (a janela de trecho de
//  SourceWindow.hpp). A camada guarda qual é (Layer::cleanSound) e a mixagem da
//  prévia e a do export leem o mesmo arquivo; corte, velocidade, curva de tempo,
//  volume e efeitos de áudio continuam valendo por cima.
//
//  Nada é decodificado ou escrito com a trava do modelo: a pessoa segue editando.
// =============================================================================
#include "aurea/Engine.hpp"
#include "aurea/audio/Audio.hpp"
#include "aurea/audio/AudioClean.hpp"
#include "aurea/media/SourceWindow.hpp"
#include "aurea/project/FileIO.hpp"
#include "aurea/timeline/Composition.hpp"
#include "aurea/timeline/Layer.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <string>
#include <thread>
#include <vector>

namespace aurea {

/// O que o trabalho precisa saber da camada, lido com a trava.
struct Engine::CleanSource {
    AssetId id;                 ///< a fonte da camada
    std::string path;           ///< arquivo lido (o limpo, quando se separa o que já foi limpo)
    std::string identity;       ///< a fonte, para o nome do resultado
    i64 length = 0;             ///< amostras a 48 kHz até o fim, na régua do original
    i64 from = 0, to = 0;       ///< trecho a processar, em amostras
    u32 channels = 2;
    f64 fps = 30.0;
    u64 session = 0;
    CompositionId composition;
};

namespace {

/// Até aqui o som inteiro é limpo: aparar ou deslizar o clipe depois não pede
/// outro processamento. Mais longo, só o que a camada usa e uma margem.
constexpr i64 kWhole = 10ll * 60 * audio::kMixRate;
constexpr i64 kMargin = 15ll * audio::kMixRate;
constexpr i64 kMilli = audio::kMixRate / 1000;      // a janela da fonte é em µs: começo em ms exato

std::filesystem::path disk_path(const std::string& utf8) {
    return std::filesystem::path(std::u8string(reinterpret_cast<const char8_t*>(utf8.data()), utf8.size()));
}

u64 fold(u64 h, const void* data, usize size) noexcept {
    const u8* p = static_cast<const u8*>(data);
    for (usize i = 0; i < size; ++i) { h ^= p[i]; h *= 1099511628211ull; }
    return h;
}

/// A trilha decodificada de um arquivo, lida em ordem por um cache próprio.
class TrackInput final : public audio::CleanInput {
public:
    TrackInput(VideoSourceFactory* factory, const std::string& path, i64 length, i64 from, i64 to, const std::atomic<bool>& cancel)
        : blocks_(factory, 12ull << 20, false), from_(from), to_(to), cancel_(cancel) {
        blocks_.register_asset(1, audio::AudioAssetRef{path, length});
    }
    [[nodiscard]] i64 frames() const noexcept override { return to_ - from_; }
    [[nodiscard]] Status read(i64 at, u32 n, f32* out) noexcept override {
        at += from_;
        while (n) {
            const i64 index = at / audio::kBlockFrames;
            const u32 in = static_cast<u32>(at - index * audio::kBlockFrames), take = std::min(n, audio::kBlockFrames - in);
            const auto block = blocks_.fetch(1, index, &cancel_);
            if (cancel_.load(std::memory_order_relaxed)) return Errc::Cancelled;
            if (!block) return Status{Errc::DecodeFailed, "som ilegivel"};
            const usize have = block->pcm.size() / 2;
            for (u32 i = 0; i < take; ++i) {
                const usize k = static_cast<usize>(in) + i;
                out[2 * i] = k < have ? block->pcm[2 * k] : 0.0f;
                out[2 * i + 1] = k < have ? block->pcm[2 * k + 1] : 0.0f;
            }
            out += static_cast<usize>(take) * 2; at += take; n -= take;
        }
        return OkStatus;
    }
private:
    audio::AudioBlockCache blocks_;
    i64 from_, to_;
    const std::atomic<bool>& cancel_;
};

/// WAV de 48 kHz e 16 bits que só ganha o nome final quando está inteiro.
class WavOutput final : public audio::CleanOutput {
public:
    WavOutput(std::string path, u32 channels, i64 frames) : path_(std::move(path)), part_(path_ + ".part"), channels_(channels) {
        file_ = fileio::open_file(part_, "wb");
        if (!file_) { status_ = Status{Errc::IoError, "nao deu para criar o arquivo de som"}; return; }
        const u32 bytes = static_cast<u32>(frames) * channels * 2u, rate = audio::kMixRate;
        u8 head[44] = {'R', 'I', 'F', 'F', 0, 0, 0, 0, 'W', 'A', 'V', 'E', 'f', 'm', 't', ' ', 16, 0, 0, 0, 1, 0, static_cast<u8>(channels), 0};
        const auto put = [&](usize at, u32 v, int n) { for (int i = 0; i < n; ++i) head[at + static_cast<usize>(i)] = static_cast<u8>(v >> (8 * i)); };
        put(4, bytes + 36, 4); put(24, rate, 4); put(28, rate * channels * 2u, 4); put(32, channels * 2u, 2); put(34, 16, 2);
        std::copy_n("data", 4, head + 36); put(40, bytes, 4);
        if (std::fwrite(head, 1, sizeof(head), file_) != sizeof(head)) status_ = Status{Errc::StorageFull, "disco cheio"};
    }
    ~WavOutput() override {
        if (file_) std::fclose(file_);
        if (!done_) (void)fileio::remove_file(part_);
    }
    WavOutput(const WavOutput&) = delete;
    WavOutput& operator=(const WavOutput&) = delete;
    [[nodiscard]] const Status& status() const noexcept { return status_; }
    [[nodiscard]] Status write(const f32* stereo, u32 n) noexcept override try {
        if (!status_.ok()) return status_;
        pcm_.resize(static_cast<usize>(n) * 2);
        audio::to_pcm16(stereo, pcm_.size(), pcm_.data());
        if (channels_ == 1) for (u32 i = 0; i < n; ++i) pcm_[i] = pcm_[2 * i];
        const usize count = static_cast<usize>(n) * channels_;
        if (std::fwrite(pcm_.data(), sizeof(i16), count, file_) != count) status_ = Status{Errc::StorageFull, "disco cheio"};
        return status_;
    } catch (const std::bad_alloc&) { return Errc::OutOfMemory; }
    [[nodiscard]] Status finish() noexcept {
        if (!status_.ok()) return status_;
        const bool closed = std::fclose(file_) == 0;
        file_ = nullptr;
        if (!closed) return Status{Errc::StorageFull, "disco cheio"};
        std::error_code error;
        try { std::filesystem::rename(disk_path(part_), disk_path(path_), error); } catch (...) { return Errc::OutOfMemory; }
        if (error) return Status{Errc::IoError, "nao deu para guardar o som"};
        done_ = true;
        return OkStatus;
    }
private:
    std::string path_, part_;
    u32 channels_;
    std::FILE* file_ = nullptr;
    std::vector<i16> pcm_;
    Status status_ = OkStatus;
    bool done_ = false;
};

/// `<pasta>/som-<conteúdo>.wav`: o mesmo pedido no mesmo som acha o arquivo pronto.
std::string result_path(const std::string& folder, const std::string& identity, i64 from, i64 to, u32 kind, f32 a, f32 b) {
    u64 h = fold(14695981039346656037ull, identity.data(), identity.size());
    const i64 range[2] = {from, to};
    const u32 what[4] = {audio::kAudioCleanVersion, kind, static_cast<u32>(std::lround(a * 1000.0f)), static_cast<u32>(std::lround(b * 1000.0f))};
    h = fold(fold(h, range, sizeof(range)), what, sizeof(what));
    char name[40];
    std::snprintf(name, sizeof(name), "som-%016llx.wav", static_cast<unsigned long long>(h));
    return folder.empty() || folder.back() == '/' || folder.back() == '\\' ? folder + name : folder + "/" + name;
}

bool complete_wav(const std::string& path, u32 channels, i64 frames) noexcept {
    try {
        std::error_code error;
        const auto size = std::filesystem::file_size(disk_path(path), error);
        return !error && size == static_cast<u64>(frames) * channels * 2u + 44u;
    } catch (...) { return false; }
}

/// Um trecho de estéreo custa ~90 MB: dois juntos cabem num celular de 4 GB.
u32 clean_workers() noexcept {
    const u32 cores = std::max(1u, std::thread::hardware_concurrency());
#if defined(__ANDROID__) || defined(__APPLE__)
    return cores >= 4 ? 2u : 1u;
#else
    return std::clamp(cores / 2, 1u, 4u);
#endif
}

/// A rede da divisão custa ~100 MB por trecho, fora os ~150 MB de base: no celular, um por vez.
u32 split_workers(bool network) noexcept {
#if defined(__ANDROID__) || defined(__APPLE__)
    return network ? 1u : clean_workers();
#else
    (void)network;
    return clean_workers();
#endif
}

/// Faltou memória ou a rede deu errado: a conta própria refaz o arquivo do começo.
bool network_failed(const Status& s) noexcept { return s.code() == Errc::OutOfMemory || s.code() == Errc::InvalidState; }

struct Busy {
    std::atomic<bool>& flag;
    bool mine;
    Busy(std::atomic<bool>& f, std::atomic<bool>& cancel, std::atomic<f32>& progress) noexcept : flag(f), mine(!f.exchange(true)) {
        if (mine) { cancel.store(false); progress.store(0.0f); }
    }
    ~Busy() { if (mine) flag.store(false, std::memory_order_release); }
};

} // namespace

/// `original`: lê a fonte mesmo que a camada já esteja limpa.
Status Engine::clean_source_locked(u64 layerId, bool original, CleanSource& out) noexcept try {
    const Composition* comp = project_ ? current_composition() : nullptr;
    if (!comp) return Status{Errc::InvalidState, "nenhum projeto aberto"};
    const Layer* l = comp->layer(LayerId::unpack(layerId));
    AssetId sound;
    const Asset* used = l ? project_->layer_sound(*l, &sound) : nullptr;
    if (!used) return Status{Errc::NotFound, "camada sem som"};
    const Asset* source = project_->asset(l->source);
    const Asset* read = original ? source : used;
    const auto samples = [](const Asset& a) {
        return a.audio.sampleCount.value > 0 && a.audio.sampleRate > 0
            ? a.audio.sampleCount.value * static_cast<i64>(audio::kMixRate) / a.audio.sampleRate
            : audio::frame_to_sample(a.duration.value, a.timebaseFps > 0.0 ? a.timebaseFps : 30.0);
    };
    out.id = l->source;
    out.path = resolve_media_for_storage(read->sourcePath);
    out.identity = read->sourcePath + "|" + std::to_string(source->contentHash) + "|" + std::to_string(source->fileSizeBytes);
    out.length = samples(*read);
    out.channels = read->audio.channels == 1 ? 1u : 2u;
    out.fps = comp->fps() > 0.0 ? comp->fps() : 30.0;
    out.session = projectSession_;
    out.composition = project_->timeline().current();
    const i64 start = read->windowStartUs * audio::kMixRate / 1'000'000;
    i64 from = start, to = out.length;
    if (to - from > kWhole) {
        f64 lo = l->source_frame_f(static_cast<f64>(l->start.value)), hi = lo;
        const i64 n = std::max<i64>(1, l->end.value - l->start.value), step = l->source_time_varies() ? std::max<i64>(1, n / 600) : n;
        for (i64 f = step; f - step < n; f += step) {
            const f64 at = l->source_frame_f(static_cast<f64>(l->start.value + std::min(f, n)));
            lo = std::min(lo, at); hi = std::max(hi, at);
        }
        from = std::max(from, static_cast<i64>(lo * audio::kMixRate / out.fps) - kMargin);
        to = std::min(to, static_cast<i64>(hi * audio::kMixRate / out.fps) + kMargin);
    }
    out.from = std::max<i64>(0, from) / kMilli * kMilli;
    out.to = to;
    if (out.to - out.from < audio::kMixRate / 20) return Status{Errc::InvalidArgument, "som curto demais"};
    if (static_cast<u64>(out.to - out.from) * out.channels * 2u + 36u > 0xFFFFFFFFull) return Status{Errc::NotSupported, "som longo demais"};
    return OkStatus;
} catch (const std::bad_alloc&) { return Errc::OutOfMemory; }

AssetId Engine::add_clean_asset_locked(const CleanSource& source, const std::string& path, const std::string& name) {
    const i64 startUs = source.from / kMilli * 1000;
    register_source_window_paths(path, startUs);
    AssetId found;
    project_->for_each_asset([&](AssetId id, const Asset& a) { if (!found.valid() && a.kind == AssetKind::Audio && a.sourcePath == path && a.windowStartUs == startUs) found = id; });
    if (found.valid()) return found;
    Asset asset;
    asset.kind = AssetKind::Audio;
    asset.name = name;
    asset.originalFilename = name;
    asset.sourcePath = path;
    asset.audio.sampleRate = audio::kMixRate;
    asset.audio.channels = source.channels;
    asset.audio.sampleCount = FrameIndex{source.to};
    asset.timebaseFps = source.fps;
    asset.duration = FrameIndex{std::max<i64>(1, static_cast<i64>(std::ceil(static_cast<f64>(source.to) * source.fps / audio::kMixRate - 1e-6)))};
    asset.windowStartUs = startUs;
    asset.fileSizeBytes = static_cast<u64>(source.to - source.from) * source.channels * 2u + 44u;
    return project_->add_asset(std::move(asset));
}

Status Engine::clean_layer_audio(u64 layerId, f32 denoise, f32 voice, const std::string& folder) noexcept try {
    audio::CleanSettings set;
    set.denoise = std::isfinite(denoise) ? std::clamp(denoise, 0.0f, 1.0f) : 0.0f;
    set.voice = std::isfinite(voice) ? std::clamp(voice, 0.0f, 1.0f) : 0.0f;
    const auto apply = [&](const CleanSource* source, const std::string& path) -> Status {
        std::lock_guard<std::mutex> lock(modelMutex_);
        drain_commands_locked();
        InlineEditScope inlineScope(*this, layerId, true);
        Composition* comp = project_ ? current_composition() : nullptr;
        Layer* l = comp ? comp->layer(LayerId::unpack(layerId)) : nullptr;
        if (!l || (source && (source->session != projectSession_ || source->composition != project_->timeline().current() || source->id != l->source)))
            return Status{Errc::Cancelled, "a camada mudou durante a limpeza"};
        if (!source && !l->cleanSound.asset.valid()) return OkStatus;
        history_.before_mutation(*comp, project_->timeline().current(), source ? "limpar o som" : "som original");
        bump_model_revision_locked();
        Layer::CleanSound clean;
        if (source) {
            const Asset* original = project_->asset(l->source);
            clean = Layer::CleanSound{add_clean_asset_locked(*source, path, original ? original->name : std::string()), l->source, set.denoise, set.voice};
        }
        l = comp->layer(LayerId::unpack(layerId));
        l->cleanSound = clean;
        comp->touch();
        project_->mark_dirty();
        request_render();
        return OkStatus;
    };
    if (!set.any()) return apply(nullptr, {});
    if (!config_.mediaFactory) return Status{Errc::InvalidState, "sem decodificador"};
    if (folder.empty()) return Status{Errc::InvalidArgument, "destino vazio"};
    Busy busy(audioCleanBusy_, audioCleanCancel_, audioCleanProgress_);
    if (!busy.mine) return Status{Errc::InvalidState, "ja ha um som em limpeza"};
    CleanSource source;
    {
        std::lock_guard<std::mutex> lock(modelMutex_);
        drain_commands_locked();
        InlineEditScope inlineScope(*this, layerId);
        if (const Status s = clean_source_locked(layerId, true, source); !s.ok()) return s;
    }
    const std::string path = result_path(folder, source.identity, source.from, source.to, 0, set.denoise, set.voice);
    if (!complete_wav(path, source.channels, source.to - source.from)) {
        TrackInput in(config_.mediaFactory, source.path, source.length, source.from, source.to, audioCleanCancel_);
        for (const bool networks : {true, false}) {
            WavOutput out(path, source.channels, source.to - source.from);
            if (!out.status().ok()) return out.status();
            const audio::CleanControl control{&audioCleanProgress_, &audioCleanCancel_, clean_workers(), networks};
            const Status s = audio::clean_sound(in, set, out, control);
            if (networks && network_failed(s)) continue;
            if (!s.ok()) return s;
            if (const Status f = out.finish(); !f.ok()) return f;
            break;
        }
    }
    if (audioCleanCancel_.load()) return Errc::Cancelled;
    return apply(&source, path);
} catch (const std::bad_alloc&) { return Errc::OutOfMemory; }

Status Engine::split_layer_voice(u64 layerId, const std::string& folder, const std::string& voiceName, const std::string& musicName,
                                 u64 created[2]) noexcept try {
    if (created) created[0] = created[1] = 0;
    if (!config_.mediaFactory) return Status{Errc::InvalidState, "sem decodificador"};
    if (folder.empty()) return Status{Errc::InvalidArgument, "destino vazio"};
    Busy busy(audioCleanBusy_, audioCleanCancel_, audioCleanProgress_);
    if (!busy.mine) return Status{Errc::InvalidState, "ja ha um som em limpeza"};
    CleanSource source;
    {
        std::lock_guard<std::mutex> lock(modelMutex_);
        drain_commands_locked();
        InlineEditScope inlineScope(*this, layerId);
        if (const Status s = clean_source_locked(layerId, false, source); !s.ok()) return s;
    }
    const i64 frames = source.to - source.from;
    const std::string voicePath = result_path(folder, source.identity, source.from, source.to, 1, 0.0f, 0.0f);
    const std::string musicPath = result_path(folder, source.identity, source.from, source.to, 2, 0.0f, 0.0f);
    if (!complete_wav(voicePath, source.channels, frames) || !complete_wav(musicPath, source.channels, frames)) {
        TrackInput in(config_.mediaFactory, source.path, source.length, source.from, source.to, audioCleanCancel_);
        for (const bool networks : {true, false}) {
            WavOutput voice(voicePath, source.channels, frames), music(musicPath, source.channels, frames);
            if (!voice.status().ok()) return voice.status();
            if (!music.status().ok()) return music.status();
            const audio::CleanControl control{&audioCleanProgress_, &audioCleanCancel_, split_workers(networks), networks};
            const Status s = audio::split_voice(in, voice, music, control);
            if (networks && network_failed(s)) continue;
            if (!s.ok()) return s;
            if (const Status f = voice.finish(); !f.ok()) return f;
            if (const Status f = music.finish(); !f.ok()) return f;
            break;
        }
    }
    if (audioCleanCancel_.load()) return Errc::Cancelled;

    std::lock_guard<std::mutex> lock(modelMutex_);
    drain_commands_locked();
    InlineEditScope inlineScope(*this, layerId, true);
    Composition* comp = project_ ? current_composition() : nullptr;
    const Layer* old = comp ? comp->layer(LayerId::unpack(layerId)) : nullptr;
    if (!old || source.session != projectSession_ || source.composition != project_->timeline().current() || source.id != old->source)
        return Status{Errc::Cancelled, "a camada mudou durante a separacao"};
    history_.before_mutation(*comp, source.composition, "separar voz e música");
    bump_model_revision_locked();
    const AssetId sounds[2] = {add_clean_asset_locked(source, voicePath, voiceName), add_clean_asset_locked(source, musicPath, musicName)};
    const Layer from = *comp->layer(LayerId::unpack(layerId));   // criar camada pode mover a tabela
    for (int i = 1; i >= 0; --i) {       // a voz por cima do instrumental
        const LayerId id = comp->add_layer(LayerKind::Audio, i ? musicName : voiceName);
        Layer* l = comp->layer(id);
        if (!l) return Status{Errc::OutOfMemory, "camada nao criada"};
        l->source = sounds[i];
        l->start = from.start; l->end = from.end; l->offset = from.offset;
        l->speed = from.speed; l->reversed = from.reversed; l->keepPitch = from.keepPitch;
        l->timeRemap = from.timeRemap; l->timeRemapEnabled = from.timeRemapEnabled;
        l->gain = from.gain; l->pan = from.pan;
        l->fadeIn = from.fadeIn; l->fadeOut = from.fadeOut;
        l->solo = from.solo;
        for (const TrackProperty p : {TrackProperty::AudioVolume, TrackProperty::Speed})
            if (const Track* t = from.tracks.find(p)) l->tracks.get_or_create(p) = *t;
        // Efeitos de áudio continuam no som; os de imagem ficam no vídeo.
        for (const EffectInstance& e : from.effects) {
            const Effect* effect = effectRegistry_.find(e.type);
            const std::string_view key = effect ? std::string_view(effect->info().key) : std::string_view();
            if (from.kind != LayerKind::Audio && !key.starts_with("aurea.audio.")) continue;
            l->effects.push_back(e);
            if (const ParameterRegistry* specs = effectRegistry_.params(e.type))
                for (u32 k = 0; k < specs->count(); ++k)
                    for (u32 c = 0; c < std::max(1u, component_count(specs->at(k).type)); ++c)
                        if (const Track* t = from.tracks.find(TrackProperty::EffectParam, e.id, param_track_key(k, c)))
                            l->tracks.get_or_create(TrackProperty::EffectParam, e.id, param_track_key(k, c)) = *t;
        }
        l->nextEffectId = std::max(l->nextEffectId, from.nextEffectId);
        if (created) created[i] = id.pack();
    }
    if (Layer* l = comp->layer(LayerId::unpack(layerId))) { l->muted = true; l->solo = false; if (l->kind == LayerKind::Video) l->audioUnlinked = true; }
    comp->touch();
    project_->mark_dirty();
    request_render();
    return OkStatus;
} catch (const std::bad_alloc&) { return Errc::OutOfMemory; }

bool Engine::audio_clean_state(u64 layerId, AudioCleanState& out) noexcept {
    out = {};
    std::lock_guard<std::mutex> lock(modelMutex_);
    InlineEditScope inlineScope(*this, layerId);
    const Composition* comp = project_ ? current_composition() : nullptr;
    const Layer* l = comp ? comp->layer(LayerId::unpack(layerId)) : nullptr;
    AssetId sound;
    if (!l || !project_->layer_sound(*l, &sound)) return false;
    if (l->cleanSound.asset.valid() && l->cleanSound.of == l->source) {
        out.denoise = l->cleanSound.denoise;
        out.voice = l->cleanSound.voice;
        out.stale = sound != l->cleanSound.asset;
    }
    return true;
}

/// O WAV é refeito por um toque; faltando (projeto trazido sem a pasta), a camada
/// volta ao som original em vez de tocar silêncio ou pedir o arquivo.
void Engine::drop_missing_clean_sound_locked() noexcept {
    if (!project_) return;
    project_->timeline().for_each_composition([&](CompositionId, Composition& c) {
        c.layers().for_each([&](LayerId, Layer& l) {
            if (!l.cleanSound.asset.valid()) return;
            const Asset* a = project_->asset(l.cleanSound.asset);
            bool there = false;
            if (a) try {
                std::error_code error;
                there = std::filesystem::exists(disk_path(resolve_media_for_storage(a->sourcePath)), error) && !error;
            } catch (...) {}
            if (!there) l.cleanSound = {};
        });
    });
}

} // namespace aurea
