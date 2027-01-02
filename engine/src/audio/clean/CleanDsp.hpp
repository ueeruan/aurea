// =============================================================================
//  Aurea / audio / clean / CleanDsp.hpp (privado da limpeza de som)
//
//  As contas de um TRECHO (segundos de som com folga dos dois lados), todas
//  fora do tempo real: cada decisão vê o passado e o futuro do instante.
//
//   ruído   piso por frequência achado nas brechas do próprio som e ganho
//           log-MMSE com presença de sinal. Tons sustentados (notas) não viram
//           piso: o piso de uma frequência não passa muito do dos vizinhos.
//   eco     predição linear de vários quadros (WPE) e supressão da cauda.
//   voz     equilíbrio de graves e agudos contra a média de fala, sibilância,
//           pausas, nível e compressão.
//   divisão máscara de voz por posição no estéreo, harmonia e repetição.
// =============================================================================
#pragma once

#include "CleanStft.hpp"

#include <array>
#include <vector>

namespace aurea::audio::clean {

/// O que vale para o arquivo inteiro, medido em trechos espalhados por ele.
struct Profile {
    std::vector<f32> noise;       ///< piso de ruído (potência por bin); vazio = não medido
    std::vector<f32> hum;         ///< frequências (Hz) de zumbido elétrico constante
    std::vector<f32> tone;        ///< correção de timbre da voz (ganho linear por bin)
    f32 speechLevel = 0.0f;       ///< RMS da fala ativa depois de limpa (linear); 0 = sem fala
    f32 sibilance = 0.0f;         ///< razão típica sibilante/corpo nos quadros de fala
};

using Channels = std::vector<Grid<cf>>;   ///< 1 ou 2

/// Potência média dos canais.
void power_of(const Channels& x, Grid<f32>& out);
/// Piso bruto de cada grupo de 8 quadros (a matéria-prima do perfil do arquivo).
void noise_minimum(const Grid<f32>& power, Grid<f32>& slow);
/// Perfil do arquivo a partir dos pisos colhidos nele. `careful`: pode haver
/// música, então só o que fica parado o arquivo inteiro conta como ruído.
void noise_profile(const std::vector<std::vector<f32>>& minima, bool careful, std::vector<f32>& out);
/// Piso de ruído por instante e frequência, em volta do perfil.
void noise_floor(const Grid<f32>& power, const std::vector<f32>& profile, bool careful, Grid<f32>& out);
struct DenoiseTuning {
    f32 floorDb = -24.0f;     ///< quanto o ruído pode baixar
    f32 over = 1.0f;          ///< excesso do piso (1 = o medido)
    bool speech = false;      ///< só fala interessa: presença também pelo quadro inteiro
};
/// Ganho 0..1 por ponto do espectrograma.
void denoise_gain(const Grid<f32>& power, const Grid<f32>& noise, const DenoiseTuning& tuning, Grid<f32>& gain);

/// Tira a reverberação prevista pelos quadros anteriores (mexe em `x`).
/// `mix` 0..1: quanto do resultado entra.
void dereverb(Channels& x, u32 iterations, f32 mix);
/// Ganho que abaixa a cauda que sobra, `strength` 0..1. `wet`: potência de antes
/// da predição; `seconds`: T60 da sala.
void tail_gain(const Grid<f32>& wet, const Grid<f32>& power, const Grid<f32>& noise, f32 seconds, f32 strength, Grid<f32>& gain);

/// Probabilidade de fala por quadro (0..1), suavizada, com a folga das pausas.
/// `wet` 0..1: quanto o som tem de eco (a cauda fraca deixa de contar como fala).
void speech_activity(const Grid<f32>& power, const Grid<f32>& noise, f32 wet, std::vector<f32>& activity);

/// Energia achada pelos dois jeitos de ver a voz, para saber se alguém canta.
struct VoiceShare { f64 spoken = 0.0, tune = 0.0; };
/// Máscara da voz numa música (0..1). `singing` 0..1: quanto entra a melodia do
/// meio (canto de nota longa, que sozinha parece instrumento).
void voice_mask(const Channels& x, f32 singing, Grid<f32>& mask, VoiceShare* share = nullptr);

/// O que a rede de ruído tiraria de um trecho (CleanSpeech.cpp).
struct SpeechCheck {
    f32 speech = 0.0f;       ///< parte do tempo em que há fala
    std::vector<f32> notes;  ///< quanto do que sai é linha fina, por frequência (nas pausas se houver)
    std::vector<f32> still;  ///< parte do tempo em que essa frequência é linha
    f32 restDb = -120.0f;    ///< o que sai nas pausas, contra o nível do trecho
    bool pauses = false;     ///< houve pausa para medir
};
/// `in` e o que a rede deixou dele (`kept`); `speech`: o que ela viu de fala (dB).
[[nodiscard]] SpeechCheck check_speech(const std::vector<f32>& in, const std::vector<f32>& kept, const std::vector<f32>& speech);

} // namespace aurea::audio::clean
