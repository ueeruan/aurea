#pragma once
// =============================================================================
//  Aurea / character / FaceTrack.hpp
//
//  As redes do Aurea Live2D (CPU, as mesmas em Android, iOS e PC): acha o
//  rosto de uma foto OU de um desenho, mede 478 pontos, 52 expressões e a pose
//  da cabeça, e separa cabelo / pele / roupa / fundo numa foto. Os modelos são
//  do MediaPipe (Google, Apache-2.0): engine/assets/character/README.md.
// =============================================================================
#include "aurea/ai/TinyNet.hpp"
#include "aurea/core/Math.hpp"

#include <array>
#include <vector>

namespace aurea::character {

inline constexpr u32 kFacePoints = 478;
inline constexpr u32 kExpressions = 52;

/// Expressões usadas (índices do MediaPipe; "Left" = lado esquerdo da PESSOA).
enum Expression : u32 {
    kBrowDownLeft = 1, kBrowDownRight = 2, kBrowInnerUp = 3, kBrowOuterUpLeft = 4, kBrowOuterUpRight = 5,
    kEyeBlinkLeft = 9, kEyeBlinkRight = 10, kEyeLookDownLeft = 11, kEyeLookDownRight = 12, kEyeLookInLeft = 13,
    kEyeLookInRight = 14, kEyeLookOutLeft = 15, kEyeLookOutRight = 16, kEyeLookUpLeft = 17, kEyeLookUpRight = 18,
    kJawOpen = 25, kMouthFrownLeft = 30, kMouthFrownRight = 31, kMouthFunnel = 32, kMouthPucker = 38,
    kMouthSmileLeft = 44, kMouthSmileRight = 45,
};

/// Contornos (índices dos 478 pontos), na ordem de desenho.
[[nodiscard]] const std::array<u16, 36>& face_oval() noexcept;
[[nodiscard]] const std::array<u16, 16>& eye_ring(u32 side) noexcept;    ///< 0 = esquerda da IMAGEM
[[nodiscard]] const std::array<u16, 10>& brow_ring(u32 side) noexcept;
[[nodiscard]] const std::array<u16, 20>& lips_ring() noexcept;
[[nodiscard]] inline u32 iris_center(u32 side) noexcept { return side == 0 ? 468u : 473u; }

struct Face {
    bool found = false;
    bool drawn = false;                         ///< veio do detector de desenho: o contorno do olho é o do traço
    f32 presence = 0.0f;                        ///< 0..1
    std::array<Vec3, kFacePoints> p{};          ///< px da imagem (z na mesma escala, − = perto)
    std::array<f32, kExpressions> expression{};
    f32 yaw = 0.0f, pitch = 0.0f, roll = 0.0f;  ///< graus: + = direita da imagem, baixo, horário
    [[nodiscard]] Vec2 at(u32 i) const noexcept { return Vec2{p[i].x, p[i].y}; }
};

/// Pirâmide RGB de um quadro (RGBA8; o alfa é composto sobre branco): o recorte
/// das redes sai sem serrilhado em qualquer tamanho de imagem.
class Picture {
public:
    void assign(const u8* rgba, u32 w, u32 h, u32 stride = 0);
    [[nodiscard]] u32 width() const noexcept { return levels_.empty() ? 0 : levels_[0].w; }
    [[nodiscard]] u32 height() const noexcept { return levels_.empty() ? 0 : levels_[0].h; }
    /// Recorte `n`×`n` RGB: centro, eixo x (px da imagem por pixel do recorte) em
    /// `angle`; valor = lo + cor·(hi − lo). Fora da imagem: a borda repetida, ou
    /// `outside` quando `clampEdge` é falso.
    void crop(Vec2 center, f32 side, f32 angle, u32 n, f32 lo, f32 hi, bool clampEdge, f32 outside, std::vector<f32>& out) const;
private:
    struct Level { u32 w = 0, h = 0; std::vector<u8> rgb; };
    std::vector<Level> levels_;
};

class FaceTracker {
public:
    [[nodiscard]] bool load();
    /// Procura o rosto na imagem inteira (e em recortes, quando ele é pequeno).
    /// `thorough` = insiste mais (imagem parada). false = sem rosto.
    bool detect(const Picture& picture, Face& out, u32 threads, bool thorough);
    /// Segue o rosto do quadro anterior; perdeu = procura de novo.
    bool track(const Picture& picture, const Face& previous, Face& out, u32 threads);
private:
    struct Box { Vec2 center; f32 size = 0.0f, angle = 0.0f, score = 0.0f; };
    void boxes(const Picture& picture, Vec2 center, f32 side, u32 threads, f32 minScore, std::vector<Box>& out);
    bool landmarks(const Picture& picture, Vec2 center, f32 side, f32 angle, Face& out, u32 threads);
    /// Um passo só: os pontos no recorte do rosto de `previous`.
    bool follow(const Picture& picture, const Face& previous, Face& out, u32 threads);
    void expressions(Face& face, u32 threads);
    ai::TinyNet detector_, landmarks_, expressions_;
    std::vector<f32> input_;
};

/// Classes da rede de partes da pessoa.
enum PersonClass : u32 { kPersonBackground = 0, kPersonHair, kPersonBody, kPersonFace, kPersonClothes, kPersonOther, kPersonClassCount };

/// Probabilidades das 6 classes em 256×256 sobre o quadrado `center`/`side`.
struct PersonMap {
    static constexpr u32 kSize = 256;
    Vec2 center{};
    f32 side = 0.0f;
    std::vector<f32> p;   ///< kSize·kSize·6
    /// Probabilidade interpolada no ponto (px da imagem); fora do quadrado = fundo.
    [[nodiscard]] std::array<f32, kPersonClassCount> at(f32 x, f32 y) const noexcept;
};

class PersonSegmenter {
public:
    [[nodiscard]] bool load();
    bool run(const Picture& picture, Vec2 center, f32 side, PersonMap& out, u32 threads);
private:
    ai::TinyNet net_;
    std::vector<f32> input_;
};

/// Modelos embutidos (definidos pelo CMake; no PC lidos de engine-assets).
enum class Model : u8 { FaceDetector = 0, FaceLandmarks, FaceExpressions, PersonParts, AnimeLandmarks, AnimeCascade };
struct ModelData { const u8* data = nullptr; usize size = 0; };
[[nodiscard]] ModelData model_data(Model model);

} // namespace aurea::character
