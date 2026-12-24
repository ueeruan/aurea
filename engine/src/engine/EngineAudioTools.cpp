// =============================================================================
//  Aurea / engine / EngineAudioTools.cpp
//
//  Ferramentas de som pedidas pelos usuários (1.2.6). As interfaces só chamam.
//
//  - `export_audio_file`: o som do projeto num WAV estéreo de 48 kHz e 16 bits,
//    a MESMA mixagem do vídeo exportado (volume, fades, efeitos de áudio).
//  - `duck_audio`: abaixa a música enquanto a voz fala. Acha as falas pelo
//    nível do som da camada de voz e grava keyframes de Volume na música, que
//    continuam editáveis. Um desfazer.
// =============================================================================
#include "aurea/Engine.hpp"
#include "aurea/audio/Audio.hpp"
#include "aurea/export/OfflineAudioBlockSource.hpp"
#include "aurea/export/OfflineAudioSnapshot.hpp"
#include "aurea/project/FileIO.hpp"
#include "aurea/timeline/Composition.hpp"
#include "aurea/timeline/Layer.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <memory>
#include <string>
#include <vector>

namespace aurea {
namespace {

constexpr u32 kMixChunk = 4096;
/// Mesmo teto da conversão de áudio em keyframes (uma hora a 30 fps).
constexpr i64 kMaxDuckFrames = 108000;

i64 sample_at(i64 frame, f64 fps) noexcept {
    return static_cast<i64>(std::llround(static_cast<long double>(frame) * audio::kMixRate / fps));
}

void put_u32(u8* p, u32 v) noexcept { for (int i = 0; i < 4; ++i) p[i] = static_cast<u8>(v >> (8 * i)); }
void put_u16(u8* p, u16 v) noexcept { p[0] = static_cast<u8>(v); p[1] = static_cast<u8>(v >> 8); }

} // namespace

std::vector<DuckSpan> duck_spans(const std::vector<f32>& levels, f64 fps, f32 sensitivity, i64 bridge) noexcept {
    std::vector<DuckSpan> out;
    if (levels.empty() || !(fps > 0.0)) return out;
    // O nível de fala é o percentil 95: um estalo sozinho não define a régua.
    std::vector<f32> sorted = levels;
    const usize top = (sorted.size() - 1) * 95 / 100;
    std::nth_element(sorted.begin(), sorted.begin() + static_cast<std::ptrdiff_t>(top), sorted.end());
    const f32 loud = 20.0f * std::log10(std::max(sorted[top], 1e-7f));
    const f32 s = std::clamp(std::isfinite(sensitivity) ? sensitivity : 50.0f, 0.0f, 100.0f);
    const f32 gate = std::pow(10.0f, std::max(loud - (8.0f + 0.32f * s), -60.0f) / 20.0f);
    const i64 shortest = std::max<i64>(1, static_cast<i64>(std::llround(0.08 * fps)));
    for (i64 i = 0; i < static_cast<i64>(levels.size()); ++i) {
        if (!(levels[static_cast<usize>(i)] >= gate)) continue;
        if (!out.empty() && i - out.back().end <= bridge) out.back().end = i + 1;
        else out.push_back(DuckSpan{i, i + 1});
    }
    std::erase_if(out, [shortest](const DuckSpan& d) { return d.end - d.begin < shortest; });
    return out;
}

f32 duck_gain(const std::vector<DuckSpan>& spans, i64 frame, f32 low, i64 down, i64 up) noexcept {
    f32 g = 1.0f;
    for (const DuckSpan& d : spans) {
        f32 k = 0.0f;   // 1 = abaixado
        if (frame >= d.begin && frame <= d.end) k = 1.0f;
        else if (frame < d.begin) k = 1.0f - static_cast<f32>(d.begin - frame) / static_cast<f32>(std::max<i64>(down, 1));
        else k = 1.0f - static_cast<f32>(frame - d.end) / static_cast<f32>(std::max<i64>(up, 1));
        g = std::min(g, 1.0f + (low - 1.0f) * std::clamp(k, 0.0f, 1.0f));
    }
    return g;
}

Status Engine::export_audio_file(const std::string& path, std::atomic<f32>* progress) noexcept {
    if (!config_.mediaFactory) return Status{Errc::InvalidState, "sem decodificador"};
    if (path.empty()) return Status{Errc::InvalidArgument, "destino vazio"};
    audio::AudioBlockCache blocks(config_.mediaFactory, 16ull << 20, false);
    // Como no vídeo: um trecho ilegível sai mudo, o resto do som continua.
    blocks.set_silence_unreadable(true);
    std::unique_ptr<OfflineAudioSnapshot> graph;
    i64 total = 0;
    {
        std::lock_guard<std::mutex> lock(modelMutex_);
        drain_commands_locked();
        const Composition* comp = project_ ? project_->timeline().composition(project_->timeline().root()) : nullptr;
        if (!comp) return Status{Errc::InvalidState, "nenhum projeto aberto"};
        const f64 fps = comp->fps();
        if (!std::isfinite(fps) || fps <= 0.0) return Status{Errc::InvalidArgument, "taxa de quadros invalida"};
        total = sample_at(comp->export_duration(true).value, fps);
        if (total <= 0) return Status{Errc::InvalidArgument, "projeto vazio"};
        if (static_cast<u64>(total) * 4u + 36u > 0xFFFFFFFFull) return Status{Errc::NotSupported, "som longo demais para um WAV"};
        auto made = OfflineAudioSnapshot::create(*comp, *project_, &blocks, &Engine::audio_path_resolver, this,
                                                 OfflineAudioSnapshot::kDefaultBlockBudget, nullptr, &effectRegistry_);
        if (!made.ok()) return made.status();
        graph = std::move(*made);
        if (!graph->snapshot() || !graph->snapshot()->audible()) return Status{Errc::NotFound, "projeto sem som"};
    }

    std::FILE* file = fileio::open_file(path, "wb");
    if (!file) return Status{Errc::IoError, "nao deu para criar o arquivo de som"};
    const u32 bytes = static_cast<u32>(total * 4);
    u8 head[44] = {'R', 'I', 'F', 'F', 0, 0, 0, 0, 'W', 'A', 'V', 'E', 'f', 'm', 't', ' '};
    put_u32(head + 4, bytes + 36);
    put_u32(head + 16, 16);
    put_u16(head + 20, 1);
    put_u16(head + 22, 2);
    put_u32(head + 24, static_cast<u32>(audio::kMixRate));
    put_u32(head + 28, static_cast<u32>(audio::kMixRate) * 4);
    put_u16(head + 32, 4);
    put_u16(head + 34, 16);
    std::copy_n("data", 4, head + 36);
    put_u32(head + 40, bytes);
    Status result = std::fwrite(head, 1, sizeof(head), file) == sizeof(head) ? OkStatus : Status{Errc::StorageFull, "disco cheio"};

    std::atomic<bool> cancel{false};
    OfflineAudioBlockSource source(blocks, cancel);
    audio::MixState state;
    std::vector<f32> mix(static_cast<usize>(kMixChunk) * audio::kMixChannels);
    std::vector<i16> pcm(mix.size());
    for (i64 at = 0; at < total && result.ok();) {
        const u32 n = static_cast<u32>(std::min<i64>(kMixChunk, total - at));
        source.begin_chunk();
        const Status mixed = graph->mix(at, n, source, mix.data(), nullptr, &state);
        if (!source.status().ok()) { result = source.status(); break; }
        if (!mixed.ok()) { result = mixed; break; }
        const usize samples = static_cast<usize>(n) * audio::kMixChannels;
        audio::to_pcm16(mix.data(), samples, pcm.data());
        if (std::fwrite(pcm.data(), sizeof(i16), samples, file) != samples) result = Status{Errc::StorageFull, "disco cheio"};
        at += n;
        if (progress) progress->store(static_cast<f32>(static_cast<f64>(at) / static_cast<f64>(total)), std::memory_order_relaxed);
    }
    if (std::fclose(file) != 0 && result.ok()) result = Status{Errc::StorageFull, "disco cheio"};
    if (!result.ok()) (void)fileio::remove_file(path);   // nada de WAV cortado
    return result;
}

Result<u32> Engine::duck_audio(u64 musicId, u64 voiceId, f32 amountDb, f32 sensitivity, f32 downSeconds, f32 upSeconds) noexcept {
    if (!config_.mediaFactory) return Status{Errc::InvalidState, "sem decodificador"};
    if (musicId == voiceId || musicId == 0 || voiceId == 0) return Status{Errc::InvalidArgument, "escolha a voz e a musica"};
    const f32 cut = std::clamp(std::isfinite(amountDb) ? amountDb : 12.0f, 0.0f, 60.0f);
    const f32 low = std::pow(10.0f, -cut / 20.0f);

    audio::AudioBlockCache blocks(config_.mediaFactory, 16ull << 20, false);
    std::shared_ptr<audio::AudioMixSnapshot> voice;
    u64 session = 0;
    u32 revision = 0;
    f64 fps = 30.0;
    i64 first = 0, last = 0;
    {
        std::lock_guard<std::mutex> lock(modelMutex_);
        drain_commands_locked();
        InlineEditScope inlineScope(*this, musicId, true);
        const Composition* comp = project_ ? current_composition() : nullptr;
        if (!comp) return Status{Errc::InvalidState, "nenhum projeto aberto"};
        const Layer* music = comp->layer(LayerId::unpack(musicId));
        const Layer* speech = comp->layer(LayerId::unpack(voiceId));
        if (!music || !speech) return Status{Errc::InvalidArgument, "camada inexistente"};
        fps = comp->fps();
        if (!std::isfinite(fps) || fps <= 0.0) return Status{Errc::InvalidArgument, "taxa de quadros invalida"};
        first = speech->start.value;
        last = speech->end.value;
        if (last <= first || music->end.value <= first || music->start.value >= last)
            return Status{Errc::InvalidArgument, "a voz e a musica nao tocam juntas"};
        if (last - first > kMaxDuckFrames) return Status{Errc::OutOfMemory, "voz longa demais"};
        voice = audio::build_layer_snapshot(*comp, *project_, voiceId, &blocks, &Engine::audio_path_resolver, this, &effectRegistry_);
        if (!voice) return Status{Errc::OutOfMemory, "retrato do audio"};
        if (!voice->audible()) return Status{Errc::NotFound, "camada sem som"};
        session = projectSession_;
        revision = modelRevision_.load(std::memory_order_acquire);
    }
    const auto stale = [&] { return modelRevision_.load(std::memory_order_acquire) != revision; };

    std::vector<f32> levels(static_cast<usize>(last - first), 0.0f);
    {
        std::atomic<bool> cancel{false};
        OfflineAudioBlockSource source(blocks, cancel);
        audio::MixState state;
        std::vector<f32> pcm(static_cast<usize>(kMixChunk) * audio::kMixChannels);
        for (i64 f = first; f < last; ++f) {
            if (stale()) return Status{Errc::Cancelled, "projeto alterado durante a analise do som"};
            const i64 end = sample_at(f + 1, fps);
            f64 energy = 0.0;
            i64 count = 0;
            for (i64 at = sample_at(f, fps); at < end;) {
                const u32 n = static_cast<u32>(std::min<i64>(kMixChunk, end - at));
                source.begin_chunk();
                audio::MixStats stats;
                audio::mix(*voice, at, n, source, pcm.data(), &stats, &state);
                if (!source.status().ok()) return source.status();
                if (stats.missingBlocks) return Status{Errc::IoError, "audio ilegivel"};
                for (usize i = 0; i < static_cast<usize>(n) * 2; ++i) if (std::isfinite(pcm[i])) energy += static_cast<f64>(pcm[i]) * pcm[i];
                count += static_cast<i64>(n) * 2;
                at += n;
            }
            levels[static_cast<usize>(f - first)] = count ? static_cast<f32>(std::sqrt(energy / static_cast<f64>(count))) : 0.0f;
        }
    }
    const auto frames_of = [&](f32 seconds, f32 fallback) {
        return std::max<i64>(1, static_cast<i64>(std::llround(std::clamp(std::isfinite(seconds) ? seconds : fallback, 0.0f, 5.0f) * fps)));
    };
    const i64 down = frames_of(downSeconds, 0.2f), up = frames_of(upSeconds, 0.5f);
    // Pausa curta demais para a música subir e descer de novo: fica abaixada.
    std::vector<DuckSpan> spans = duck_spans(levels, fps, sensitivity, std::max(down + up, static_cast<i64>(std::llround(0.35 * fps))));
    if (spans.empty()) return static_cast<u32>(0);
    for (DuckSpan& d : spans) { d.begin += first; d.end += first; }

    std::lock_guard<std::mutex> lock(modelMutex_);
    InlineEditScope inlineScope(*this, musicId, true);
    Composition* comp = project_ ? current_composition() : nullptr;
    Layer* music = comp ? comp->layer(LayerId::unpack(musicId)) : nullptr;
    if (!music || session != projectSession_ || stale()) return Status{Errc::Cancelled, "projeto alterado durante a analise do som"};

    const Track* had = music->tracks.find(TrackProperty::AudioVolume);
    // Aplicar de novo com outros valores parte do volume de ANTES do primeiro
    // abaixar (enquanto ninguém mexeu nos keyframes), em vez de somar os dois.
    Track base = had ? *had : Track{};
    if (!had) base.staticValue = 1.0f;
    if (base.has_expression()) return Status{Errc::NotSupported, "o volume da musica usa uma expressao"};
    const auto same_keys = [](const std::vector<Keyframe>& a, const std::vector<Keyframe>& b) {
        return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](const Keyframe& x, const Keyframe& y) {
            return x.time.value == y.time.value && x.value == y.value;
        });
    };
    if (had && duckMemory_.layer == musicId && duckMemory_.session == projectSession_ && same_keys(had->keys, duckMemory_.result))
        base = duckMemory_.base;

    const i64 from = music->start.value, to = music->end.value;
    std::vector<i64> at;
    const auto add = [&](i64 f) { if (f >= from && f <= to) at.push_back(f); };
    for (const DuckSpan& d : spans) { add(d.begin - down); add(d.begin); add(d.end); add(d.end + up); }
    add(from);
    const bool animated = base.animated();
    if (animated) {
        // Volume que já anda: os keyframes dele e amostras a cada 0,1 s, porque
        // o produto de duas rampas não é uma rampa.
        for (const Keyframe& k : base.keys) add(music->timeline_time(k.time).value);
        const i64 a = std::max(from, music->timeline_time(base.keys.front().time).value);
        const i64 b = std::min(to, music->timeline_time(base.keys.back().time).value);
        const i64 step = std::max<i64>(1, static_cast<i64>(std::llround(fps * 0.1)));
        for (i64 f = a; f < b; f += step) add(f);
    }
    std::sort(at.begin(), at.end());
    at.erase(std::unique(at.begin(), at.end()), at.end());

    const CompositionId composition = project_->timeline().current();
    history_.before_mutation(*comp, composition, "abaixar a música com a voz");
    bump_model_revision_locked();
    Track& track = music->tracks.get_or_create(TrackProperty::AudioVolume);
    track.keys.clear();
    track.freeEases.clear();
    track.keys.reserve(at.size());
    for (const i64 f : at) {
        Keyframe k;
        k.time = music->local_time(FrameIndex{f});
        const f32 own = base.sample_keys(k.time);
        k.value = std::max(0.0f, own * duck_gain(spans, f, low, down, up));
        k.interp = Interpolation::Linear;
        track.keys.push_back(k);
    }
    track.staticValue = track.keys.empty() ? base.staticValue : track.keys.front().value;
    duckMemory_ = DuckMemory{musicId, projectSession_, std::move(base), track.keys};
    comp->touch();
    project_->mark_dirty();
    request_render();
    return static_cast<u32>(spans.size());
}

} // namespace aurea
