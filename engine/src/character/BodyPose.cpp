// =============================================================================
//  Aurea / character / BodyPose.cpp — ver BodyPose.hpp.
// =============================================================================
#include "aurea/character/BodyPose.hpp"

#include "aurea/ai/IllustratedPose.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <thread>
#include <vector>

namespace aurea::character {

bool find_body(const u8* rgba, u32 w, u32 h, const std::vector<u8>& labels, const face_rig::Anchors& anchors, f32 angle,
               face_rig::BodyJoints& out) {
    out = face_rig::BodyJoints{};
    const usize n = static_cast<usize>(w) * h;
    if (!rgba || w < 16 || h < 16 || labels.size() != n) return false;
    const face_rig::Rig rig = face_rig::rig_of(anchors, static_cast<f32>(w), static_cast<f32>(h));
    const f32 faceW = 2.0f * rig.faceR.x;
    const auto person = [&](usize i) { return labels[i] < face_rig::kPartRoleCount && labels[i] != face_rig::kPartBackground; };
    u32 x0 = w, y0 = h, x1 = 0, y1 = 0;
    for (u32 y = 0; y < h; ++y)
        for (u32 x = 0; x < w; ++x)
            if (person(static_cast<usize>(y) * w + x)) { x0 = std::min(x0, x); y0 = std::min(y0, y); x1 = std::max(x1, x + 1); y1 = std::max(y1, y + 1); }
    if (x1 <= x0 || y1 <= y0) return false;
    // Só o rosto na imagem: não há corpo para procurar.
    if (static_cast<f32>(y1) < rig.neck.y + 0.5f * rig.faceR.y) return false;

    // Duas versões da imagem, já reduzidas: inteira e só o personagem.
    const f32 full = std::max(static_cast<f32>(y1 - y0), static_cast<f32>(x1 - x0) * 4.0f / 3.0f), faceH = 1.15f * faceW;
    const u32 k = std::max(1u, static_cast<u32>(std::min(full * 1.28f, 4.0f * faceH) / 256.0f));
    const u32 sw = std::max(w / k, 8u), sh = std::max(h / k, 8u);
    std::array<std::vector<u8>, 2> picture;
    for (auto& p : picture) p.resize(static_cast<usize>(sw) * sh * 3);
    for (u32 y = 0; y < sh; ++y)
        for (u32 x = 0; x < sw; ++x) {
            f32 sum[2][3] = {};
            u32 count = 0;
            for (u32 b = y * k; b < std::min((y + 1) * k, h); ++b)
                for (u32 a = x * k; a < std::min((x + 1) * k, w); ++a) {
                    const usize i = static_cast<usize>(b) * w + a;
                    const f32 alpha = static_cast<f32>(rgba[i * 4 + 3]) / 255.0f, cut = person(i) ? alpha : 0.0f;
                    for (u32 m = 0; m < 3; ++m) {
                        sum[0][m] += static_cast<f32>(rgba[i * 4 + m]) * alpha + 176.0f * (1.0f - alpha);
                        sum[1][m] += static_cast<f32>(rgba[i * 4 + m]) * cut + 176.0f * (1.0f - cut);
                    }
                    ++count;
                }
            for (u32 v = 0; v < 2; ++v)
                for (u32 m = 0; m < 3; ++m)
                    picture[v][(static_cast<usize>(y) * sw + x) * 3 + m] = static_cast<u8>(std::clamp(sum[v][m] / static_cast<f32>(std::max(count, 1u)) + 0.5f, 0.0f, 255.0f));
        }

    ai::BodyJointNet net;
    if (!net.load()) return false;
    struct Look { Vec2 center; f32 height; };
    std::vector<Look> looks;
    const Vec2 middle{0.5f * static_cast<f32>(x0 + x1), 0.5f * static_cast<f32>(y0 + y1)};
    looks.push_back({middle, 1.28f * full});
    looks.push_back({middle, 1.6f * full});
    for (const f32 q : {4.0f, 6.0f, 8.5f})
        if (q * faceH < 1.5f * full) looks.push_back({Vec2{rig.face.x, rig.neck.y + 0.12f * q * faceH}, q * faceH});
    std::vector<ai::BodyJointNet::Crop> crops;
    const f32 scale = 1.0f / static_cast<f32>(k);
    for (const Look& l : looks)
        for (u32 tilted = 0; tilted < (std::fabs(angle) > 0.05f ? 2u : 1u); ++tilted)
            for (u32 mirror = 0; mirror < 2; ++mirror)
                crops.push_back({l.center * scale, l.height * scale, tilted ? -angle : 0.0f, mirror != 0});
    constexpr u32 kJoints = ai::BodyJointNet::kJoints;
    static_assert(kJoints == face_rig::BodyJoints::kCount);
    std::vector<std::array<Vec3, kJoints>> reads(crops.size());
    std::vector<u8> ok(crops.size(), 0);
    const u32 threads = std::clamp(std::thread::hardware_concurrency() / 2u, 1u, 4u);
    const auto work = [&](u32 first) {
        for (usize i = first; i < crops.size(); i += threads)
            ok[i] = net.run(picture[crops[i].mirror ? 1 : 0].data(), sw, sh, crops[i], reads[i].data()) ? 1 : 0;
    };
    std::vector<std::thread> pool;
    // Sem thread livre no processo o std::thread lança: a parte dele roda aqui.
    u32 started = 1;
    try {
        pool.reserve(threads - 1);
        for (; started < threads; ++started) pool.emplace_back([&work, t = started] { work(t); });
    } catch (...) {
    }
    work(0);
    for (u32 t = started; t < threads; ++t) work(t);
    for (std::thread& t : pool) t.join();
    const u32 good = static_cast<u32>(std::count(ok.begin(), ok.end(), u8{1}));
    if (good < 2) return false;

    // A junta fica onde mais leituras (pesadas pela confiança) concordam.
    const f32 spread = static_cast<f32>(k) / (0.22f * faceW);
    for (u32 j = 0; j < kJoints; ++j) {
        f32 best = 0.0f;
        for (usize a = 0; a < reads.size(); ++a) {
            if (!ok[a]) continue;
            f32 score = 0.0f;
            Vec2 sum{};
            for (usize b = 0; b < reads.size(); ++b) {
                if (!ok[b]) continue;
                const f32 dx = (reads[b][j].x - reads[a][j].x) * spread, dy = (reads[b][j].y - reads[a][j].y) * spread;
                const f32 weight = reads[b][j].z * reads[b][j].z * std::exp(-dx * dx - dy * dy);
                score += weight;
                sum += Vec2{reads[b][j].x, reads[b][j].y} * weight;
            }
            if (score > best) {
                best = score;
                out.joint[j] = Vec3{sum.x / score * static_cast<f32>(k), sum.y / score * static_cast<f32>(k), std::sqrt(score / static_cast<f32>(good))};
            }
        }
    }
    out.found = true;
    return true;
}

u32 add_limbs(const u8* rgba, u32 w, u32 h, f32 angle, face_rig::Anchors& anchors, face_rig::PartSet& set) {
    for (face_rig::LimbBones& l : anchors.limb) l = face_rig::LimbBones{};
    face_rig::BodyJoints joints;
    if (!find_body(rgba, w, h, set.labels, anchors, angle, joints)) return 0;
    const u32 made = face_rig::split_limbs(rgba, w, h, anchors, joints, set, anchors.limb);
    const f32 fw = static_cast<f32>(w), fh = static_cast<f32>(h);
    for (face_rig::LimbBones& l : anchors.limb) {
        for (Vec2* p : {&l.root, &l.mid, &l.end, &l.tip}) *p = Vec2{p->x / fw, p->y / fh};
        l.radius /= fw;
    }
    return made;
}

} // namespace aurea::character
