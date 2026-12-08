#pragma once
#include "aurea/Engine.hpp"
#include <memory>
namespace aurea::windows {
/// Reserva do Media Foundation: HEVC (iPhone), AV1, VP9, ProRes e outros só
/// abrem no MF com extensões da Microsoft Store, que muita gente não tem.
/// `hardware`: tenta o D3D11VA da placa antes do software.
std::unique_ptr<VideoDecoderBackend> open_ffmpeg_video(const char* path, bool hardware, bool thumbnail) noexcept;
std::unique_ptr<audio::AudioDecoderBackend> open_ffmpeg_audio(const char* path) noexcept;
/// Instante (µs) da primeira amostra do fluxo no relógio do contêiner, com a
/// lista de edição aplicada (pode ser negativo: preparo do codec, corte no
/// meio do GOP). Falso = não deu para ler.
bool container_first_pts(const char* path, bool video, i64& us) noexcept;
}
