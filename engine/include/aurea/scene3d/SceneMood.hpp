// =============================================================================
//  Aurea / scene3d / SceneMood.hpp
//
//  AMBIENTES PRONTOS da cena 3D (painel Ambiente 3D): um toque acerta luz,
//  chão, névoa, brilho e cor de uma vez (Engine::apply_scene3d_mood, um passo
//  de desfazer). E os CARTÕES do painel: cada opção (ambiente pronto, fonte de
//  luz, tipo de chão) mostra uma foto pequena dela — uma bola cromada e uma
//  fosca iluminadas pelo estúdio de verdade, no chão de verdade —, calculada na
//  CPU, igual nas duas plataformas, sem esperar o render do quadro.
// =============================================================================
#pragma once

#include "aurea/core/Math.hpp"
#include "aurea/core/Types.hpp"

#include <vector>

namespace aurea::scene3d {

/// O que um ambiente pronto grava na composição.
struct SceneMood {
    const char* key;
    u32  studio;
    f32  intensity, rotation, exposure;
    u32  floorMode;
    Vec3 floorColor;       ///< linear
    f32  floorRoughness, floorReflectivity, floorContact, floorFade;
    f32  wetness, puddleSize;
    bool fog;
    f32  fogDensity, fogRays;
    Vec3 fogColor;         ///< linear
    bool bloom;
    f32  bloomIntensity, bloomThreshold;
    u32  toneMapper;
};

inline constexpr u32 kSceneMoodCount = 10;
/// 0 = o padrão de um projeto novo (serve de "voltar ao começo"). Os índices
/// são da interface (não vão para o arquivo do projeto): a lista pode crescer.
[[nodiscard]] const SceneMood& scene_mood(u32 index) noexcept;

/// Tipos de chão do painel, na ordem dos cartões.
enum class FloorLook : u32 { None = 0, ShadowOnly, Matte, Mirror, Wet };
inline constexpr u32 kFloorLookCount = 5;

enum class SceneCard : u32 { Mood = 0, Light = 1, Floor = 2 };
inline constexpr u32 kSceneCardMinSide = 24;
inline constexpr u32 kSceneCardMaxSide = 320;

/// O cartão `index` do tipo `kind`: `w`×`h` RGBA8 sRGB opaco. Vazio = índice ou
/// tamanho fora da faixa. Determinístico; alguns ms — chamar fora da tela.
[[nodiscard]] std::vector<u8> render_scene_card(SceneCard kind, u32 index, u32 w, u32 h);

} // namespace aurea::scene3d
