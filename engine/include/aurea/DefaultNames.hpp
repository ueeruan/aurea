#pragma once

// Os nomes que o motor dá ao que ele cria (camadas, máscaras, grupos). A interface
// passa os textos no idioma do app; sem isso ficam os de sempre, em português.
#include <array>
#include <mutex>
#include <string>
#include <vector>

namespace aurea {

enum class DefaultName : unsigned {
    Text, Text3D, Particles, Particles3D, Captions, Tracking, TrackedCamera, Drawing, Freehand,
    ReflectiveFloor, Mask, Animator, Path, Stroke, Outline, Frame, Group, Rectangle, Ellipse,
    Polygon, Star, Null, Null3D, Camera3D, Precomposition, DirectionalLight, PointLight, SpotLight,
    AmbientLight, Flare3D,
    // 05/12/2026 (testadora: "Quadrado" com o app em inglês): camada vetorial e as
    // formas de `Engine::add_shape`, NA ORDEM DOS PRESETS (0..34). Só se acrescenta no fim.
    VectorDrawing, Vector,
    ShapeCircle, ShapeRoundedSquare, ShapeCross, ShapeRing, ShapeTriangle, ShapeSlice, ShapeHexagon,
    ShapeFlower, ShapeArrow, ShapeHexagonDots, ShapeSquare, ShapeStar, ShapeCapsule, ShapeRoundedRect,
    ShapeRightTriangle, ShapeOctagon, ShapePentagon, ShapeTrapezoid, ShapeParallelogram, ShapeStar4,
    ShapeStar6, ShapeGear, ShapeDoubleArrow, ShapeBurst, ShapeLine, ShapeDiamond, ShapeHeart, ShapeSeal,
    ShapeArc, ShapeBubble, ShapeBolt, ShapeWave, ShapeBlob, ShapeMoon, ShapeTeardrop,
    Count
};

/// Quantos presets de forma têm nome (`ShapeCircle` + preset).
inline constexpr unsigned kShapePresetNames =
    static_cast<unsigned>(DefaultName::ShapeTeardrop) - static_cast<unsigned>(DefaultName::ShapeCircle) + 1;

namespace detail {
inline std::mutex& default_names_mutex() { static std::mutex m; return m; }
inline std::array<std::string, static_cast<std::size_t>(DefaultName::Count)>& default_names() {
    static std::array<std::string, static_cast<std::size_t>(DefaultName::Count)> names{
        "Texto", "Texto 3D", "Partículas", "Partículas 3D", "Legendas", "Rastreio", "Câmera rastreada",
        "Desenho", "Desenho à mão livre", "Reflective Floor", "Mascara", "Animador", "Caminho", "Traço",
        "Contorno", "Quadro", "Grupo", "Retângulo", "Elipse", "Polígono", "Estrela",
        "Nulo", "Nulo 3D", "Câmera 3D", "Pré-composição", "Luz direcional", "Luz pontual",
        "Luz spot", "Luz ambiente", "Flare 3D",
        "Desenho vetorial", "Vetor",
        "Círculo", "Quadrado arredondado", "Cruz", "Anel", "Triângulo", "Fatia", "Hexágono",
        "Flor", "Seta", "Hexágono (pontos)", "Quadrado", "Estrela", "Cápsula", "Retângulo arredondado",
        "Triângulo retângulo", "Octógono", "Pentágono", "Trapézio", "Paralelogramo", "Estrela de 4 pontas",
        "Estrela de 6 pontas", "Engrenagem", "Seta dupla", "Explosão", "Linha", "Losango", "Coração", "Selo",
        "Arco", "Balão de fala", "Raio", "Onda", "Blob", "Lua", "Gota"};
    return names;
}
}  // namespace detail

inline std::string default_name(DefaultName id) {
    std::lock_guard<std::mutex> lock(detail::default_names_mutex());
    return detail::default_names()[static_cast<std::size_t>(id)];
}

/// O nome da camada que nasce do preset `preset` de `Engine::add_shape` (preset
/// fora da tabela usa o último, como o próprio add_shape).
inline std::string shape_preset_name(unsigned preset) {
    const unsigned i = preset < kShapePresetNames ? preset : kShapePresetNames - 1;
    return default_name(static_cast<DefaultName>(static_cast<unsigned>(DefaultName::ShapeCircle) + i));
}

/// Uma lista na ordem de DefaultName. Lista mais curta (interface de antes de
/// nomes novos entrarem no fim do enum) troca só os primeiros; mais longa é ignorada.
inline void set_default_names(const std::vector<std::string>& names) {
    if (names.empty() || names.size() > static_cast<std::size_t>(DefaultName::Count)) return;
    std::lock_guard<std::mutex> lock(detail::default_names_mutex());
    for (std::size_t i = 0; i < names.size(); ++i) if (!names[i].empty()) detail::default_names()[i] = names[i];
}

}  // namespace aurea
