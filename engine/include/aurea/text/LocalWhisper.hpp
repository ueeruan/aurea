#pragma once
#include "aurea/core/Result.hpp"
#include "aurea/text/Captions.hpp"
#include <atomic>
#include <functional>
namespace aurea { class VideoSourceFactory; }
namespace aurea::text {
// The decoder and model belong to this job, never to the preview render thread.
Result<std::vector<CaptionWord>> transcribe_local(
    VideoSourceFactory& factory, const std::string& source, const std::string& model,
    const std::string& language, std::atomic<bool>& cancelled,
    const std::function<void(int)>& progress, double start = 0, double end = 0, bool translateEnglish = false,
    bool lyrics = false, const std::string& lyricsHint = {}) noexcept;
// 1.2.0 (biblioteca de edits) `lyrics`: letra cantada por cima de instrumentos.
// Lê a música inteira em janelas de 28 s (sem procurar trechos de "fala" pela
// energia), não descarta segmentos por "não é fala" e não apaga repetições (o
// refrão repete de verdade). As legendas continuam no modo de fala.
// `lyricsHint`: a letra que o usuário colou; vai como contexto (prompt) de cada
// janela e puxa o modelo para as palavras certas (o Whisper pequeno sozinho mal
// ouve voz cantada por cima de instrumentos).

/// 0.4.1 (legendas na nuvem): um trecho de fala gravado em WAV 16 kHz mono 16 bits.
struct SpeechChunk { std::string path; double start = 0, end = 0; };
/// O áudio da mídia em trechos para mandar a um transcritor remoto: corta no ponto
/// mais quieto entre 25 e 45 s (a palavra não fica partida entre dois trechos) e
/// pula os trechos sem fala (silêncio não é enviado nem cobrado). Os arquivos vão
/// para `dir` (chunk_000.wav…); quem chama apaga depois.
Result<std::vector<SpeechChunk>> export_speech_chunks(
    VideoSourceFactory& factory, const std::string& source, const std::string& dir,
    std::atomic<bool>& cancelled, const std::function<void(int)>& progress) noexcept;

/// 1.0.8 (edição automática): o áudio inteiro da mídia em 16 kHz mono (até
/// `maxSeconds`), para a análise da fala, da música e dos sons.
Result<std::vector<float>> decode_mono16k(VideoSourceFactory& factory, const std::string& source,
    std::atomic<bool>& cancelled, double maxSeconds = 1200.0) noexcept;
}
