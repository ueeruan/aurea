// =============================================================================
//  Aurea / playback / Playback.hpp
//
//  PlaybackClock + PlaybackController + FrameScheduler.
//
//  O RELÓGIO MESTRE É TROCÁVEL. Hoje a referência é o relógio monotônico do
//  sistema; quando o mixer de áudio existir, ele implementa `MasterClock` e
//  passa a ditar o tempo — o vídeo segue o áudio, nunca o contrário (o ouvido
//  percebe 20 ms de salto; o olho não percebe um frame repetido). Nada fora
//  deste arquivo muda quando isso acontecer.
//
//  O CONTROLLER é a única fonte da verdade sobre "em que instante estamos":
//  play, pause, seek, scrub (com direção e velocidade do dedo), passo de frame,
//  loop e velocidade. O resto do motor pergunta a ele.
//
//  O FRAME SCHEDULER compara o frame que o relógio pede com o último mostrado:
//  pulou frame da composição → conta como perdido. É esse número que o painel
//  DEV mostra e que alimenta o preview adaptativo.
// =============================================================================
#pragma once

#include "aurea/core/Time.hpp"
#include "aurea/core/Types.hpp"

namespace aurea {

/// Fonte de tempo mestre. O áudio vai implementar isto.
class MasterClock {
public:
    virtual ~MasterClock() = default;
    /// O relógio está entregando tempo confiável agora? (áudio ainda não
    /// começou a tocar → não; o controller cai no relógio do sistema.)
    [[nodiscard]] virtual bool available() const noexcept = 0;
    /// Posição de mídia em ns.
    [[nodiscard]] virtual i64 position_ns() const noexcept = 0;
};

class PlaybackClock {
public:
    /// `nowNs` é o relógio monotônico. Recebido de fora para os testes
    /// poderem simular o tempo.
    void start(i64 mediaNs, u64 nowNs, f32 speed) noexcept;
    void stop(u64 nowNs) noexcept;
    void seek(i64 mediaNs, u64 nowNs) noexcept;
    void set_speed(f32 speed, u64 nowNs) noexcept;

    [[nodiscard]] i64 media_ns(u64 nowNs) const noexcept;
    [[nodiscard]] bool running() const noexcept { return running_; }

    void set_master(const MasterClock* master) noexcept { master_ = master; }
    [[nodiscard]] bool using_master() const noexcept { return master_ && master_->available(); }

private:
    const MasterClock* master_ = nullptr;
    i64  anchorMediaNs_ = 0;
    u64  anchorNowNs_ = 0;
    f32  speed_ = 1.0f;
    bool running_ = false;
};

enum class PlaybackMode : u8 { Paused = 0, Playing, Scrubbing };

class PlaybackController {
public:
    void configure(f64 fps, FrameIndex duration) noexcept;
    /// Inclusive editing boundary; negative restores unrestricted navigation.
    void set_navigation_end(FrameIndex end) noexcept { navigationEnd_ = end; }
    /// Área de trabalho (work area): tocando, a reprodução fica em [in, out)
    /// — o play de fora dela começa no `in` e o fim volta ao `in` (com loop)
    /// ou para no último quadro dela. in >= out (ou negativo) = sem área.
    void set_play_range(FrameIndex in, FrameIndex out) noexcept { rangeIn_ = in; rangeOut_ = out; }
    [[nodiscard]] bool has_play_range() const noexcept {
        return rangeIn_.value >= 0 && rangeOut_.value > rangeIn_.value && rangeOut_.value <= duration_.value;
    }
    [[nodiscard]] FrameIndex playback_end() const noexcept { return has_play_range() ? rangeOut_ : duration_; }

    void play(u64 nowNs) noexcept;
    void pause(u64 nowNs) noexcept;
    void toggle(u64 nowNs) noexcept;
    void seek(FrameIndex frame, u64 nowNs) noexcept;

    void begin_scrub(u64 nowNs) noexcept;
    void scrub(FrameIndex frame, u64 nowNs) noexcept;
    void end_scrub(u64 nowNs) noexcept;

    /// Avança/recua N frames (pausado).
    void step(i32 frames, u64 nowNs) noexcept;

    void set_loop(bool loop) noexcept { loop_ = loop; }
    void set_speed(f32 speed, u64 nowNs) noexcept;

    /// Segura o relógio no quadro atual sem sair de Playing: a prévia parou de
    /// entregar quadros (PresentationWatchdog) e a agulha não pode seguir
    /// sozinha. Segurar e soltar reancoram o relógio no quadro atual; pause,
    /// play, seek e scrub soltam.
    void set_held(bool held, u64 nowNs) noexcept;
    [[nodiscard]] bool held() const noexcept { return held_; }

    /// Avança o relógio. Chamado uma vez por frame de display. Tocando, faz o
    /// loop ou para no fim.
    FrameIndex update(u64 nowNs) noexcept;

    [[nodiscard]] PlaybackMode mode() const noexcept { return mode_; }
    [[nodiscard]] bool playing() const noexcept { return mode_ == PlaybackMode::Playing; }
    [[nodiscard]] FrameIndex current() const noexcept { return current_; }
    [[nodiscard]] i64 current_ns() const noexcept { return currentNs_; }
    [[nodiscard]] FrameIndex duration() const noexcept { return duration_; }
    [[nodiscard]] f64 fps() const noexcept { return fps_; }
    [[nodiscard]] f32 speed() const noexcept { return speed_; }
    [[nodiscard]] bool loop() const noexcept { return loop_; }
    /// +1 para a frente, -1 para trás, 0 parado. No scrub, é a direção do dedo.
    [[nodiscard]] i32 direction() const noexcept { return direction_; }
    /// Frames por segundo que o dedo está varrendo (scrub). O decode usa para
    /// decidir quanto vale a pena adiantar.
    [[nodiscard]] f32 scrub_velocity() const noexcept { return scrubVelocity_; }
    /// Muda a cada descontinuidade (seek, salto de scrub, loop).
    [[nodiscard]] u64 generation() const noexcept { return generation_; }
    /// Época do DECODE: muda no seek, no play do fim e no loop — NÃO a cada
    /// passo do scrub. Trocar a época aborta o decode em curso; se cada passo
    /// do dedo trocasse, nenhum quadro chegaria enquanto o dedo anda (a tela
    /// ficava preta no scrub). Os passos do scrub são alvos novos do mesmo
    /// decoder, que já coalesce/segue andando sozinho.
    [[nodiscard]] u64 media_epoch() const noexcept { return mediaEpoch_; }

    [[nodiscard]] PlaybackClock& clock() noexcept { return clock_; }

private:
    [[nodiscard]] FrameIndex clamp_frame(FrameIndex f) const noexcept;
    [[nodiscard]] i64 frame_to_ns(FrameIndex f) const noexcept;
    [[nodiscard]] FrameIndex ns_to_frame(i64 ns) const noexcept;

    PlaybackClock clock_;
    PlaybackMode mode_ = PlaybackMode::Paused;
    f64 fps_ = 30.0;
    FrameIndex duration_{1};
    FrameIndex navigationEnd_{-1};
    FrameIndex rangeIn_{-1};
    FrameIndex rangeOut_{-1};
    FrameIndex current_{0};
    i64 currentNs_ = 0;
    f32 speed_ = 1.0f;
    bool loop_ = false;
    i32 direction_ = 0;
    f32 scrubVelocity_ = 0.0f;
    u64 lastScrubNs_ = 0;
    /// Sem nenhum passo do dedo por este tempo, o scrub se fecha sozinho
    /// (`update`). A UI que o abriu pode desaparecer no meio do gesto.
    static constexpr u64 kScrubAbandonNs = 1'500'000'000ull;
    FrameIndex lastScrubFrame_{0};
    bool wasPlayingBeforeScrub_ = false;
    bool held_ = false;
    u64 generation_ = 1;
    u64 mediaEpoch_ = 1;
};

/// A agulha só anda enquanto a prévia entrega quadros (0.4.5).
///
/// O relógio do transporte é o do sistema (ou o do som): se o render parar de
/// apresentar — decoder sem quadro, GPU falhando, cena pesada demais — ele
/// seguia andando sozinho, e a timeline se afastava da imagem congelada ou
/// preta. Tocando, este vigia compara a agulha com o último quadro COMPLETO
/// que chegou à tela (sem camada de vídeo faltando): a agulha adiante dele por
/// mais de kStallNs sem quadro novo → segura o relógio onde está
/// (PlaybackController::set_held) até um quadro completo chegar. A espera é
/// limitada (kMaxHoldNs): mídia quebrada ou GPU perdida não podem prender o
/// play para sempre — solta e não segura de novo até um quadro completo.
/// Só a thread de render usa (renderMutex_).
class PresentationWatchdog {
public:
    static constexpr u64 kStallNs = 500'000'000ull;
    static constexpr u64 kMaxHoldNs = 1'500'000'000ull;

    enum class Action : u8 { None = 0, Hold, Release };

    /// A cada quadro do motor, depois do update do relógio. `playing` falso
    /// zera a observação (pausa, fim, buffering).
    [[nodiscard]] Action observe(bool playing, bool held, i64 playhead, u64 nowNs) noexcept;
    /// Um quadro chegou à tela. `complete` = nenhuma camada de vídeo faltando.
    void presented(i64 frame, bool playing, bool complete) noexcept;
    void reset() noexcept { *this = PresentationWatchdog{}; }

    [[nodiscard]] u32 holds() const noexcept { return holds_; }
    [[nodiscard]] bool yielded() const noexcept { return yielded_; }

private:
    i64 shown_ = -1;         ///< último quadro completo mostrado tocando
    u64 lagSinceNs_ = 0;     ///< desde quando a agulha está adiante de shown_
    u64 heldSinceNs_ = 0;
    bool wasPlaying_ = false;
    bool yielded_ = false;   ///< desistiu de segurar até o próximo quadro completo
    u32 holds_ = 0;
};

/// Conta frames perdidos e decide se há o que desenhar.
class FrameScheduler {
public:
    /// Registra o frame que foi efetivamente mostrado.
    void presented(FrameIndex frame, bool playing) noexcept;

    [[nodiscard]] u32 dropped_total() const noexcept { return dropped_; }
    [[nodiscard]] u32 dropped_recent() const noexcept { return droppedWindow_; }
    /// Chamado a cada segundo pelo painel: zera a janela recente.
    void roll_window() noexcept { droppedWindow_ = 0; }
    void reset() noexcept { dropped_ = 0; droppedWindow_ = 0; hasLast_ = false; }

private:
    FrameIndex last_{0};
    bool hasLast_ = false;
    u32 dropped_ = 0;
    u32 droppedWindow_ = 0;
};

} // namespace aurea
