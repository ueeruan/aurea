#pragma once
// =============================================================================
//  Aurea / effects / FaceRigPartEdit.hpp
//
//  "Corrigir partes" do Aurea Live2D: a pessoa pinta por cima do personagem já
//  separado e diz de que parte é aquele pedaço (o laço que foi parar no cabelo,
//  a mecha que ficou na roupa). Não refaz a separação: só as partes tocadas
//  mudam, o que fica escondido é preenchido e a soma em repouso continua sendo
//  a imagem. Vale para personagem de qualquer versão: a imagem e o mapa saem das
//  próprias partes. CPU, determinístico, sem Engine.
// =============================================================================
#include "aurea/effects/FaceRigParts.hpp"

#include <utility>
#include <vector>

namespace aurea::face_rig {

class PartEditor {
public:
    static constexpr u32 kErase = 255;   ///< papel "tirar do personagem"

    /// Partes na ordem de desenho (de trás para a frente), com `width`/`height` e `drawing`.
    bool open(PartSet&& set, const Rig& rig);
    [[nodiscard]] bool ready() const noexcept { return !role_.empty(); }
    [[nodiscard]] u32 width() const noexcept { return set_.width; }
    [[nodiscard]] u32 height() const noexcept { return set_.height; }
    [[nodiscard]] bool has(u32 role) const noexcept;
    [[nodiscard]] bool changed() const noexcept;
    [[nodiscard]] u32 steps() const noexcept { return static_cast<u32>(undo_.size()); }
    /// O papel do pixel (kErase = vazio).
    [[nodiscard]] u32 role_at(i32 x, i32 y) const noexcept;

    /// Um trecho do pincel, em px da imagem. `snap`: só pega o que tem a cor de
    /// onde o pincel passa, sem atravessar o traço. `first` abre um passo de desfazer.
    bool stroke(Vec2 from, Vec2 to, f32 radius, u32 role, bool snap, bool first);
    /// Solta o pincel: fecha os furinhos que sobraram por dentro do traço.
    void lift(f32 radius);
    /// Um toque: a área da mesma cor (sem atravessar o traço) passa para `role`.
    bool fill(Vec2 at, u32 role);
    bool undo();

    /// A imagem com a parte `role` acesa e o resto apagado, em `w`×`h` (RGBA8 de alfa reto).
    void view(u32 role, u32 w, u32 h, u8* rgba) const;

    /// Refaz as partes tocadas. `touched` = os papéis que mudaram (a parte nova
    /// entra em `parts()` no lugar dela). Pesado.
    bool apply(std::vector<u32>& touched);
    [[nodiscard]] const PartSet& set() const noexcept { return set_; }

private:
    using Step = std::vector<std::pair<u32, u8>>;
    [[nodiscard]] usize at(i32 x, i32 y) const noexcept { return static_cast<usize>(y) * set_.width + static_cast<usize>(x); }
    [[nodiscard]] u8 target(u32 role) const noexcept;
    void give(usize i, u8 role);
    Part& part_for(u32 role, u32 x0, u32 y0, u32 x1, u32 y1);

    PartSet set_;
    Rig rig_{};
    std::vector<u8> image_;            ///< RGBA8 de alfa reto: a soma das partes
    std::vector<u8> role_, original_;
    std::vector<Step> undo_;
    std::vector<u8> marked_;           ///< 1 = pintado neste passo
};

} // namespace aurea::face_rig
