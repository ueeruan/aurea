// =============================================================================
//  Aurea / animation / Curve.hpp
//
//  Motor de keyframes.
//
//  Decisões que valem registrar:
//
//  1. NÃO existe um objeto por keyframe. Keyframes de uma propriedade moram num
//     vetor plano, ordenado por tempo. Uma layer com 500 keyframes em 12
//     propriedades custa 12 vetores, não 6000 objetos. Avaliar um frame é uma
//     busca binária num vetor contíguo — cabe no cache.
//
//  2. Sem alocação na avaliação. `sample()` recebe o tempo e devolve um float,
//     sempre com o mesmo custo previsível.
//
//  3. O que é animável é decidido por dado, não por hierarquia de classes: uma
//     Track tem um `TrackProperty` e o avaliador é um único switch. Adicionar
//     uma propriedade nova não cria tipo novo nem quebra o serializador.
// =============================================================================
#pragma once

#include "aurea/core/Types.hpp"
#include "aurea/core/Math.hpp"
#include "aurea/animation/FreeEase.hpp"

#include <algorithm>
#include <atomic>
#include <memory>
#include <vector>

namespace aurea {

namespace expr { struct TrackExpression; }

/// Um keyframe. 48 bytes, POD, memcpy-ável para o arquivo .aurea.
struct Keyframe {
    FrameIndex    time{0};
    f32           value = 0.0f;

    /// Curva de saída deste keyframe até o próximo. Guardado no keyframe da
    /// ESQUERDA porque é a borda que pertence ao intervalo.
    Interpolation interp = Interpolation::Linear;

    /// Control points do bezier de saída. Ignorados quando interp não é
    /// Bezier/CustomCurve.
    f32 bx1 = 0.33f, by1 = 0.0f, bx2 = 0.67f, by2 = 1.0f;

    /// Handle de velocidade no editor de curvas (em unidades de valor por
    /// segundo). Zero = a curva é definida só pelos control points normalizados.
    /// Existe para o graph editor poder mostrar tangentes livres.
    f32 tangentIn  = 0.0f;
    f32 tangentOut = 0.0f;

    /// Rótulo de easing escolhido na UI (ex.: "Ease Out Quart"), só para a UI
    /// mostrar o que o usuário escolheu. Não participa da avaliação.
    u16 easingPreset = 0;

    /// Força da bézier de saída (1..3): a mesma curva aplicada de novo sobre o
    /// próprio resultado — ×2 e ×3 acentuam o ease sem mexer nas alças (como no
    /// app antigo). 1 = a bézier simples, que é o que todo projeto gravado antes
    /// deste campo tem. Só vale para Bezier/CustomCurve. Mora no preenchimento
    /// do fim da struct: o tamanho continua 48 bytes.
    u8 easePower = 1;

    /// Lote K (AE): bits kKeyAutoBezier / kKeyContinuous / kKeyRoving. Zero =
    /// o keyframe de sempre (alças só do usuário). Também mora no
    /// preenchimento: o tamanho continua 48 bytes. v73 no arquivo.
    u8 flags = 0;

    [[nodiscard]] bool operator<(FrameIndex other) const noexcept { return time < other; }
    [[nodiscard]] bool operator<(const Keyframe& o) const noexcept { return time < o.time; }
};

static_assert(std::is_trivially_copyable_v<Keyframe>, "Keyframe vai cru para o .aurea");
static_assert(sizeof(Keyframe) == 48, "easePower e flags cabem no preenchimento");

/// Bézier automática temporal (AE "Auto Bezier"): as duas alças do key saem da
/// inclinação entre os vizinhos e são refeitas quando ele ou um vizinho muda.
inline constexpr u8 kKeyAutoBezier = 1u << 0;
/// Bézier contínua (AE "Continuous Bezier"): a velocidade de chegada e a de
/// saída são a mesma (a média das duas quando algo muda).
inline constexpr u8 kKeyContinuous = 1u << 1;
/// Vagante (AE "Rove Across Time"): key de posição do meio cujo tempo segue o
/// comprimento do caminho entre os keys fixos vizinhos (velocidade constante).
inline constexpr u8 kKeyRoving = 1u << 2;
inline constexpr u8 kKeyFlagMask = kKeyAutoBezier | kKeyContinuous | kKeyRoving;

/// Força válida (1..3); 0 ou lixo de arquivo viram 1.
[[nodiscard]] constexpr u8 clamp_ease_power(u32 power) noexcept {
    return power < 1 ? u8{1} : (power > 3 ? u8{3} : static_cast<u8>(power));
}

/// A mistura do trecho que SAI de `a` no progresso `t01` (0..1): o easing do
/// keyframe e, se for bézier, repetido `easePower` vezes. É a única conta de
/// trecho — `Track::sample_keys`, a velocidade do clipe e os gráficos da UI
/// (CurveMath.kt / AnimationTools.swift) usam esta mesma regra.
[[nodiscard]] inline f32 keyframe_ease(const Keyframe& a, f32 t01) noexcept {
    f32 u = apply_easing(a.interp, t01, a.bx1, a.by1, a.bx2, a.by2);
    if (a.interp == Interpolation::Bezier || a.interp == Interpolation::CustomCurve) {
        for (u8 i = 1; i < clamp_ease_power(a.easePower); ++i) u = cubic_bezier(a.bx1, a.by1, a.bx2, a.by2, u);
    }
    return u;
}

/// Curva livre de UM trecho (Interpolation::FreeCurve): os pontos do keyframe
/// em `time`. Imutável e compartilhada entre cópias da Track (histórico,
/// duplicar), como a expressão.
struct FreeEaseKey {
    FrameIndex time{0};
    std::shared_ptr<const std::vector<FreeEasePoint>> points;
};

/// O trecho amostrado para o gráfico da UI: `count` valores de `keyframe_ease`
/// em t = i/(count−1), com a ponta final em 1 (o trecho chega no próximo
/// keyframe; o "manter" pula ali). As telas desenham ESTES números — a mesma
/// conta que avalia o projeto, não uma cópia dela. Devolve quantos escreveu.
[[nodiscard]] inline u32 sample_keyframe_ease(const Keyframe& a, f32* out, u32 count) noexcept {
    if (!out || count < 2) return 0;
    for (u32 i = 0; i + 1 < count; ++i) {
        out[i] = keyframe_ease(a, static_cast<f32>(i) / static_cast<f32>(count - 1));
    }
    out[count - 1] = 1.0f;
    return count;
}

/// O mesmo trecho visto de trás para a frente, g(u) = 1 − f(1 − u), para as
/// curvas com parâmetros: Elástico e Overshoot (com ou sem parâmetros gravados)
/// e o Quique configurável. Falso = a curva não tem essa forma de espelhar (o
/// Quique antigo fica como está).
inline bool mirror_parametric_ease(Keyframe& k) noexcept {
    if (!ease_has_mirror_param(k.interp)) return false;
    if (k.by2 != kEaseParamMarker) {
        if (k.interp == Interpolation::Bounce) return false;
        // Sem parâmetros gravados: os padrões, que são a curva que já se via.
        k.bx1 = k.interp == Interpolation::Elastic ? kElasticDefaultCycles : kOvershootDefaultAmount;
        k.by1 = k.interp == Interpolation::Elastic ? kElasticDefaultDamping : 0.0f;
        k.bx2 = 1.0f;
        k.by2 = kEaseParamMarker;
    }
    k.bx2 = k.bx2 < 0.5f ? 1.0f : 0.0f;
    return true;
}

/// Cache de índice lido e escrito por várias threads ao mesmo tempo (render,
/// mixagem de áudio, consultas da UI): atômico com ordem relaxada (bug B3 do
/// gap_system). O valor é só uma dica — quem lê valida antes de usar —, então
/// relaxado basta; o atômico só tira a corrida (UB) do acesso. Copiável como
/// um u32 para a Track continuar um valor comum (histórico, duplicar).
class RelaxedIndex {
public:
    constexpr RelaxedIndex() noexcept = default;
    RelaxedIndex(u32 v) noexcept : v_(v) {}
    RelaxedIndex(const RelaxedIndex& o) noexcept : v_(o.load()) {}
    RelaxedIndex& operator=(const RelaxedIndex& o) noexcept { store(o.load()); return *this; }
    RelaxedIndex& operator=(u32 v) noexcept { store(v); return *this; }
    operator u32() const noexcept { return load(); }
    [[nodiscard]] u32 load() const noexcept { return v_.load(std::memory_order_relaxed); }
    void store(u32 v) noexcept { v_.store(v, std::memory_order_relaxed); }
private:
    std::atomic<u32> v_{0};
};

/// Uma propriedade animável de uma layer — ou uma propriedade estática, se
/// tiver zero ou um keyframe.
///
/// A mesma estrutura serve para os dois casos de propósito: "opacidade = 0.8"
/// é uma track com um keyframe em t=0, e "opacidade animada" é a mesma track
/// com N keyframes. A UI não precisa de caminho de código diferente para
/// animar algo que ainda não era animado.
struct Track {
    TrackProperty      property = TrackProperty::Opacity;
    u32                effectIndex      = kInvalidIndex;
    u32                effectParamIndex = 0;

    /// Valor usado quando a track está vazia. É o valor "de fábrica".
    f32                staticValue = 0.0f;

    std::vector<Keyframe> keys;

    /// Cache do último índice avaliado. Reprodução anda para frente, então a
    /// busca binária quase sempre cai no mesmo intervalo — guardar o índice
    /// transforma a busca em um teste.
    mutable RelaxedIndex lastIndex{0u};

    /// Expressão (expr/Expression.hpp): nula = sem expressão. O objeto é
    /// imutável e compartilhado entre cópias da track (histórico, duplicar);
    /// trocar a expressão troca o ponteiro. `expressionEnabled` mora aqui, e
    /// não no objeto, para desligar/ligar ser desfazível como qualquer ajuste.
    std::shared_ptr<const expr::TrackExpression> expression;
    bool expressionEnabled = true;

    /// Curvas livres (Interpolation::FreeCurve) dos trechos, por tempo do
    /// keyframe da esquerda, em ordem. Só vale a entrada cujo keyframe é
    /// FreeCurve; sem entrada, o trecho usa a bézier aproximada do keyframe.
    /// `set_interpolation`, `move`, `remove` e `clear` mantêm em dia; quem
    /// reescreve `keys` direto deixa no máximo uma entrada sem uso (ignorada e
    /// não gravada).
    std::vector<FreeEaseKey> freeEases;

    [[nodiscard]] bool has_expression() const noexcept { return expression && expressionEnabled; }

    /// Os pontos da curva livre do trecho que sai do keyframe em `t` (nulo = sem).
    [[nodiscard]] const std::vector<FreeEasePoint>* free_ease(FrameIndex t) const noexcept {
        for (const FreeEaseKey& e : freeEases) if (e.time == t) return e.points.get();
        return nullptr;
    }
    /// Grava (higienizados) os pontos do trecho que sai de `t`. Não mexe no keyframe.
    void put_free_ease(FrameIndex t, std::vector<FreeEasePoint> points);
    void erase_free_ease(FrameIndex t) noexcept;

    /// A mistura do trecho que sai de `keys[i]` no progresso `t01`: a curva
    /// livre (se o keyframe é FreeCurve e tem pontos) ou `keyframe_ease`. É a
    /// conta que `sample_keys` e o caminho espacial usam.
    [[nodiscard]] f32 key_ease(usize i, f32 t01) const noexcept {
        const Keyframe& a = keys[i];
        if (a.interp == Interpolation::FreeCurve) {
            if (const std::vector<FreeEasePoint>* p = free_ease(a.time)) return free_ease_eval(*p, t01);
        }
        return keyframe_ease(a, t01);
    }

    /// A propriedade muda no tempo: keyframes ou uma expressão ligada (uma
    /// expressão pode depender do tempo, de outra camada ou de um controle).
    [[nodiscard]] bool animated() const noexcept { return keys.size() > 1 || has_expression(); }
    /// Há algo além do valor parado da camada: keyframe ou expressão. É a
    /// pergunta que os leitores fazem antes de trocar o valor do Transform
    /// pelo da track.
    [[nodiscard]] bool driven() const noexcept { return !keys.empty() || has_expression(); }
    [[nodiscard]] bool empty() const noexcept { return keys.empty(); }

    /// Define o valor usado quando a track não tem keyframe (ou tem só um).
    /// Sem keyframe, a track inteira vira um valor parado — e uma layer com 30
    /// propriedades ajustadas e nenhuma animada não carrega 30 vetores.
    void set_static(f32 value) noexcept { staticValue = value; }

    /// Índice do keyframe exatamente neste tempo, ou kInvalidIndex.
    [[nodiscard]] u32 find_exact(FrameIndex t) const noexcept;

    /// Índice do keyframe em ou antes de `t`. kInvalidIndex se `t` é antes do
    /// primeiro.
    [[nodiscard]] u32 find_before(FrameIndex t) const noexcept;

    /// Valor da propriedade em `t`, COM a expressão (se houver e estiver
    /// ligada). Sem keyframe, o valor parado é `staticValue`.
    [[nodiscard]] f32 sample(FrameIndex t) const noexcept;
    /// Avaliação subframe real: mantém Hold e curvas dentro da exposição.
    [[nodiscard]] f32 sample_f(f64 t) const noexcept;

    /// Como `sample`, mas sem keyframe o valor parado é `fallback` (o campo da
    /// camada que quem chama usaria — a posição do Transform, por exemplo). É
    /// a leitura dos renderers: `tr ? tr->value_or(t, base) : base`.
    [[nodiscard]] f32 value_or(FrameIndex t, f32 fallback) const noexcept;
    [[nodiscard]] f32 value_or_f(f64 t, f32 fallback) const noexcept;

    /// Só os keyframes (valor "pré-expressão"): editar keyframe, o graph
    /// editor e o próprio avaliador (`value`, loopOut) leem daqui.
    [[nodiscard]] f32 sample_keys(FrameIndex t) const noexcept;
    [[nodiscard]] f32 sample_keys_f(f64 t) const noexcept;

    /// Insere ou substitui um keyframe em `t`. Devolve o índice resultante.
    u32 set(FrameIndex t, f32 value, Interpolation interp = Interpolation::Linear) noexcept;

    /// Remove o keyframe em `t`. Devolve true se removeu.
    bool remove(FrameIndex t) noexcept;

    /// Move o keyframe de `from` para `to`, mantendo a ordem. Devolve o novo
    /// índice, ou kInvalidIndex.
    u32 move(FrameIndex from, FrameIndex to) noexcept;

    /// `power` 0 = mantém a força atual do keyframe; 1..3 = nova força.
    /// Alças escolhidas à mão: o key e o seguinte deixam de ser automáticos
    /// (kKeyAutoBezier), como ao puxar a alça no AE.
    void set_interpolation(FrameIndex t, Interpolation in, f32 bx1, f32 by1,
                           f32 bx2, f32 by2, u8 power = 0) noexcept;

    /// Lote K: refaz as alças dos keys com kKeyAutoBezier / kKeyContinuous
    /// (a track inteira; sem nenhum desses keys não faz nada). `set` e `move`
    /// já chamam; quem reescreve `keys` direto chama depois.
    void resolve_auto_handles() noexcept;
    [[nodiscard]] bool has_auto_handles() const noexcept {
        for (const Keyframe& k : keys) if (k.flags & (kKeyAutoBezier | kKeyContinuous)) return true;
        return false;
    }

    /// Primeiro e último tempo com keyframe. Usados para desenhar a barra de
    /// keyframes na timeline sem varrer tudo a cada quadro.
    [[nodiscard]] FrameIndex first_time() const noexcept {
        return keys.empty() ? FrameIndex{0} : keys.front().time;
    }
    [[nodiscard]] FrameIndex last_time() const noexcept {
        return keys.empty() ? FrameIndex{0} : keys.back().time;
    }

    void clear() noexcept { keys.clear(); freeEases.clear(); lastIndex = 0; }
};

/// Conjunto de tracks de uma layer. Acesso por propriedade é linear no número
/// de tracks ativas — na prática 5 a 15, e o vetor é pequeno o bastante para
/// caber no cache.
class TrackSet {
public:
    static constexpr u32 kInlineCapacity = 16;

    TrackSet() { tracks_.reserve(kInlineCapacity); }

    /// Devolve a track da propriedade, criando se não existir.
    [[nodiscard]] Track& get_or_create(TrackProperty p, u32 effectIndex = kInvalidIndex,
                                       u32 effectParamIndex = 0) noexcept;

    /// Devolve nullptr se a propriedade não é animada nem tem valor próprio —
    /// nesse caso quem chama usa o valor padrão da layer.
    [[nodiscard]] Track* find(TrackProperty p, u32 effectIndex = kInvalidIndex,
                              u32 effectParamIndex = 0) noexcept;
    [[nodiscard]] const Track* find(TrackProperty p, u32 effectIndex = kInvalidIndex,
                                    u32 effectParamIndex = 0) const noexcept;

    /// Valor avaliado, ou `fallback` se a track não existe.
    [[nodiscard]] f32 sample_or(TrackProperty p, FrameIndex t, f32 fallback,
                                u32 effectIndex = kInvalidIndex,
                                u32 effectParamIndex = 0) const noexcept;
    [[nodiscard]] f32 sample_or_f(TrackProperty p, f64 t, f32 fallback,
                                  u32 effectIndex = kInvalidIndex,
                                  u32 effectParamIndex = 0) const noexcept;

    /// Define um valor estático (cria a track se preciso, sem animar).
    void set_static(TrackProperty p, f32 value, u32 effectIndex = kInvalidIndex,
                    u32 effectParamIndex = 0) noexcept;

    /// Verdadeiro se QUALQUER track tem mais de um keyframe (ou expressão). É o que decide se
    /// a layer precisa de avaliação animada no frame ou pode usar o cache.
    [[nodiscard]] bool has_animation() const noexcept;

    [[nodiscard]] bool empty() const noexcept { return tracks_.empty(); }
    [[nodiscard]] u32 size() const noexcept { return static_cast<u32>(tracks_.size()); }
    [[nodiscard]] Track& at(u32 i) noexcept { return tracks_[i]; }
    [[nodiscard]] const Track& at(u32 i) const noexcept { return tracks_[i]; }

    void clear() noexcept { tracks_.clear(); }

    /// Remove as tracks em que `pred(track)` é verdadeiro.
    template <class Pred>
    void remove_if(Pred pred) {
        tracks_.erase(std::remove_if(tracks_.begin(), tracks_.end(), pred), tracks_.end());
    }
    /// Acrescenta uma track pronta (quem chama garante que a chave é nova).
    void add(Track t) { tracks_.push_back(std::move(t)); }

private:
    std::vector<Track> tracks_;
};

} // namespace aurea
