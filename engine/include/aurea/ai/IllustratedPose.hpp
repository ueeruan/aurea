#pragma once

#include "aurea/core/Math.hpp"
#include "aurea/core/Types.hpp"

#include <memory>

namespace aurea::ai {

inline constexpr u32 kIllustratedPoseFloats = 2 + 33 * 4;

/// Optional local RTMPose HumanArt model. Input is top-down premultiplied RGBA8.
/// Output has the same normalized layout as the platform pose estimators.
[[nodiscard]] bool detect_illustrated_pose(const u8* rgba, u32 width, u32 height, u32 stride,
                                          const char* modelPrefix, f32* pose) noexcept;

/// Juntas do corpo (COCO) numa foto ou num DESENHO, com o modelo embutido no
/// motor (assets/character/body-joints.*). Uma leitura por recorte; quem junta
/// várias é character/BodyPose.hpp.
class BodyJointNet {
public:
    static constexpr u32 kJoints = 17;
    /// Recorte em px da imagem: centro, altura (a largura é 3/4) e giro (rad).
    struct Crop {
        Vec2 center{};
        f32 height = 0.0f, angle = 0.0f;
        bool mirror = false;
    };
    BodyJointNet();
    ~BodyJointNet();
    BodyJointNet(const BodyJointNet&) = delete;
    BodyJointNet& operator=(const BodyJointNet&) = delete;
    /// false = modelo fora do binário ou sem memória.
    bool load() noexcept;
    /// `rgb`: RGB8 opaco, `width`×`height`. `out[j]` = x, y (px) e confiança 0..1.
    bool run(const u8* rgb, u32 width, u32 height, const Crop& crop, Vec3* out) const noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace aurea::ai
