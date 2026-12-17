// Aurea / character / FaceTrack.cpp — ver o cabeçalho.
#include "aurea/character/FaceTrack.hpp"

#include <algorithm>
#include <cmath>

namespace aurea::character {
namespace {

constexpr f32 kLandmarkScale = 1.5f;   ///< recorte = 1,5× o rosto (como o MediaPipe)

/// Os 146 pontos que a rede de expressões lê.
constexpr u16 kExpressionPoints[146] = {
    0, 1, 4, 5, 6, 7, 8, 10, 13, 14, 17, 21, 33, 37, 39, 40, 46, 52, 53, 54, 55, 58, 61, 63, 65, 66, 67, 70, 78, 80, 81, 82, 84, 87, 88, 91,
    93, 95, 103, 105, 107, 109, 127, 132, 133, 136, 144, 145, 146, 148, 149, 150, 152, 153, 154, 155, 157, 158, 159, 160, 161, 162, 163, 168,
    172, 173, 176, 178, 181, 185, 191, 195, 197, 234, 246, 249, 251, 263, 267, 269, 270, 276, 282, 283, 284, 285, 288, 291, 293, 295, 296, 297,
    300, 308, 310, 311, 312, 314, 317, 318, 321, 323, 324, 332, 334, 336, 338, 356, 361, 362, 365, 373, 374, 375, 377, 378, 379, 380, 381, 382,
    384, 385, 386, 387, 388, 389, 390, 397, 398, 400, 402, 405, 409, 415, 454, 466, 468, 469, 470, 471, 472, 473, 474, 475, 476, 477};

constexpr std::array<u16, 36> kOval = {10, 338, 297, 332, 284, 251, 389, 356, 454, 323, 361, 288, 397, 365, 379, 378, 400, 377, 152, 148, 176, 149,
                                       150, 136, 172, 58, 132, 93, 234, 127, 162, 21, 54, 103, 67, 109};
constexpr std::array<u16, 16> kEye[2] = {{33, 246, 161, 160, 159, 158, 157, 173, 133, 155, 154, 153, 145, 144, 163, 7},
                                         {263, 466, 388, 387, 386, 385, 384, 398, 362, 382, 381, 380, 374, 373, 390, 249}};
constexpr std::array<u16, 10> kBrow[2] = {{70, 63, 105, 66, 107, 55, 65, 52, 53, 46}, {300, 293, 334, 296, 336, 285, 295, 282, 283, 276}};
constexpr std::array<u16, 20> kLips = {61, 185, 40, 39, 37, 0, 267, 269, 270, 409, 291, 375, 321, 405, 314, 17, 84, 181, 91, 146};

f32 sigmoid(f32 x) noexcept { return 1.0f / (1.0f + std::exp(-clampf(x, -60.0f, 60.0f))); }

} // namespace

const std::array<u16, 36>& face_oval() noexcept { return kOval; }
const std::array<u16, 16>& eye_ring(u32 side) noexcept { return kEye[side & 1]; }
const std::array<u16, 10>& brow_ring(u32 side) noexcept { return kBrow[side & 1]; }
const std::array<u16, 20>& lips_ring() noexcept { return kLips; }

// -----------------------------------------------------------------------------

void Picture::assign(const u8* rgba, u32 w, u32 h, u32 stride) {
    levels_.clear();
    if (!rgba || !w || !h) return;
    if (!stride) stride = w * 4;
    Level base{w, h, {}};
    base.rgb.resize(static_cast<usize>(w) * h * 3);
    for (u32 y = 0; y < h; ++y) {
        const u8* s = rgba + static_cast<usize>(y) * stride;
        u8* d = &base.rgb[static_cast<usize>(y) * w * 3];
        for (u32 x = 0; x < w; ++x, s += 4, d += 3) {
            const u32 a = s[3];
            for (u32 k = 0; k < 3; ++k) d[k] = a == 255 ? s[k] : static_cast<u8>((s[k] * a + 255u * (255u - a) + 127u) / 255u);
        }
    }
    levels_.push_back(std::move(base));
    while (levels_.back().w > 64 && levels_.back().h > 64 && levels_.size() < 8) {
        const Level& s = levels_.back();
        Level d{s.w / 2, s.h / 2, {}};
        d.rgb.resize(static_cast<usize>(d.w) * d.h * 3);
        for (u32 y = 0; y < d.h; ++y)
            for (u32 x = 0; x < d.w; ++x)
                for (u32 k = 0; k < 3; ++k) {
                    const usize o = (static_cast<usize>(y) * 2 * s.w + x * 2) * 3 + k, r = static_cast<usize>(s.w) * 3;
                    d.rgb[(static_cast<usize>(y) * d.w + x) * 3 + k] = static_cast<u8>((s.rgb[o] + s.rgb[o + 3] + s.rgb[o + r] + s.rgb[o + r + 3] + 2) / 4);
                }
        levels_.push_back(std::move(d));
    }
}

void Picture::crop(Vec2 center, f32 side, f32 angle, u32 n, f32 lo, f32 hi, bool clampEdge, f32 outside, std::vector<f32>& out) const {
    out.assign(static_cast<usize>(n) * n * 3, outside);
    if (levels_.empty() || !(side > 0.0f)) return;
    const f32 step = side / static_cast<f32>(n);
    usize level = 0;
    while (level + 1 < levels_.size() && step >= static_cast<f32>(2u << level) * 0.75f) ++level;
    const Level& l = levels_[level];
    const f32 sx = static_cast<f32>(l.w) / static_cast<f32>(levels_[0].w), sy = static_cast<f32>(l.h) / static_cast<f32>(levels_[0].h);
    const f32 c = std::cos(angle) * step, s = std::sin(angle) * step, half = 0.5f * static_cast<f32>(n);
    const i32 W = static_cast<i32>(l.w), H = static_cast<i32>(l.h);
    for (u32 y = 0; y < n; ++y)
        for (u32 x = 0; x < n; ++x) {
            const f32 u = static_cast<f32>(x) + 0.5f - half, v = static_cast<f32>(y) + 0.5f - half;
            const f32 px = (center.x + c * u - s * v) * sx - 0.5f, py = (center.y + s * u + c * v) * sy - 0.5f;
            if (!clampEdge && (px < -0.5f || py < -0.5f || px > static_cast<f32>(W) - 0.5f || py > static_cast<f32>(H) - 0.5f)) continue;
            const f32 fx = clampf(px, 0.0f, static_cast<f32>(W - 1)), fy = clampf(py, 0.0f, static_cast<f32>(H - 1));
            const i32 x0 = static_cast<i32>(fx), y0 = static_cast<i32>(fy), x1 = std::min(x0 + 1, W - 1), y1 = std::min(y0 + 1, H - 1);
            const f32 tx = fx - static_cast<f32>(x0), ty = fy - static_cast<f32>(y0);
            const u8* a = &l.rgb[(static_cast<usize>(y0) * l.w + static_cast<usize>(x0)) * 3];
            const u8* b = &l.rgb[(static_cast<usize>(y0) * l.w + static_cast<usize>(x1)) * 3];
            const u8* p = &l.rgb[(static_cast<usize>(y1) * l.w + static_cast<usize>(x0)) * 3];
            const u8* q = &l.rgb[(static_cast<usize>(y1) * l.w + static_cast<usize>(x1)) * 3];
            f32* o = &out[(static_cast<usize>(y) * n + x) * 3];
            for (u32 k = 0; k < 3; ++k) {
                const f32 top = static_cast<f32>(a[k]) + tx * static_cast<f32>(b[k] - a[k]), low = static_cast<f32>(p[k]) + tx * static_cast<f32>(q[k] - p[k]);
                o[k] = lo + (hi - lo) * (top + ty * (low - top)) / 255.0f;
            }
        }
}

// -----------------------------------------------------------------------------

bool FaceTracker::load() {
    const auto open = [](ai::TinyNet& net, Model model) {
        if (net.loaded()) return true;
        const ModelData d = model_data(model);
        return d.data && net.load(d.data, d.size);
    };
    return open(detector_, Model::FaceDetector) && open(landmarks_, Model::FaceLandmarks) && open(expressions_, Model::FaceExpressions);
}

void FaceTracker::boxes(const Picture& picture, Vec2 center, f32 side, u32 threads, f32 minScore, std::vector<Box>& out) {
    constexpr u32 n = 128;
    picture.crop(center, side, 0.0f, n, -1.0f, 1.0f, false, -1.0f, input_);
    if (!detector_.run(input_.data(), threads)) return;
    // Âncoras do BlazeFace curto: 16×16×2 e 8×8×6 (a caixa é relativa ao centro da célula).
    const std::vector<f32>& reg = detector_.output(0).size() > detector_.output(1).size() ? detector_.output(0) : detector_.output(1);
    const std::vector<f32>& score = detector_.output(0).size() > detector_.output(1).size() ? detector_.output(1) : detector_.output(0);
    if (reg.size() < 896 * 16 || score.size() < 896) return;
    const f32 px = side / static_cast<f32>(n);
    const Vec2 origin{center.x - 0.5f * side, center.y - 0.5f * side};
    for (u32 i = 0; i < 896; ++i) {
        const f32 s = sigmoid(score[i]);
        if (s < minScore) continue;
        const u32 grid = i < 512 ? 16u : 8u, cell = i < 512 ? i / 2 : (i - 512) / 6;
        const f32 stride = 128.0f / static_cast<f32>(grid);
        const f32 ax = (static_cast<f32>(cell % grid) + 0.5f) * stride, ay = (static_cast<f32>(cell / grid) + 0.5f) * stride;
        const f32* r = &reg[static_cast<usize>(i) * 16];
        const auto point = [&](f32 x, f32 y) { return Vec2{origin.x + (ax + x) * px, origin.y + (ay + y) * px}; };
        const Vec2 eyeA = point(r[4], r[5]), eyeB = point(r[6], r[7]);
        Box b;
        b.center = point(r[0], r[1]);
        b.size = std::max(r[2], r[3]) * px;
        b.angle = std::atan2(eyeB.y - eyeA.y, eyeB.x - eyeA.x);
        b.score = s;
        if (!(b.size > 4.0f) || !std::isfinite(b.angle)) continue;
        bool merged = false;
        for (Box& k : out)
            if (std::hypot(k.center.x - b.center.x, k.center.y - b.center.y) < 0.45f * std::max(k.size, b.size)) {
                if (b.score > k.score) k = b;
                merged = true;
                break;
            }
        if (!merged) out.push_back(b);
    }
}

bool FaceTracker::landmarks(const Picture& picture, Vec2 center, f32 side, f32 angle, Face& out, u32 threads) {
    constexpr u32 n = 256;
    picture.crop(center, side, angle, n, 0.0f, 1.0f, true, 0.0f, input_);
    if (!landmarks_.run(input_.data(), threads)) return false;
    const std::vector<f32>& v = landmarks_.output(0);
    if (v.size() < kFacePoints * 3 || landmarks_.output(1).empty()) return false;
    out.presence = sigmoid(landmarks_.output(1)[0]);
    const f32 k = side / static_cast<f32>(n), c = std::cos(angle), s = std::sin(angle);
    for (u32 i = 0; i < kFacePoints; ++i) {
        const f32 x = (v[i * 3] - 128.0f) * k, y = (v[i * 3 + 1] - 128.0f) * k;
        out.p[i] = Vec3{center.x + c * x - s * y, center.y + s * x + c * y, v[i * 3 + 2] * k};
        if (!std::isfinite(out.p[i].x) || !std::isfinite(out.p[i].y) || !std::isfinite(out.p[i].z)) return false;
    }
    // Pose pela base ortonormal dos pontos rígidos (têmporas, olhos, testa e queixo).
    const auto sub = [&](u32 a, u32 b) { return Vec3{out.p[a].x - out.p[b].x, out.p[a].y - out.p[b].y, out.p[a].z - out.p[b].z}; };
    const Vec3 a = sub(454, 234), b = sub(263, 33), d = sub(152, 10);
    const Vec3 right{a.x + b.x, a.y + b.y, a.z + b.z};
    const f32 rl = std::max(std::sqrt(right.x * right.x + right.y * right.y + right.z * right.z), 1e-6f);
    out.roll = std::atan2(right.y, right.x) * kRad2Deg;
    // + = o nariz aponta para a direita da imagem: o lado direito vai para longe (z +).
    out.yaw = std::asin(clampf(right.z / rl, -1.0f, 1.0f)) * kRad2Deg;
    const f32 dl = std::max(std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z), 1e-6f);
    out.pitch = std::asin(clampf(d.z / dl, -1.0f, 1.0f)) * kRad2Deg;
    out.found = out.presence > 0.5f;
    return out.found;
}

void FaceTracker::expressions(Face& face, u32 threads) {
    f32 in[146 * 2];
    for (u32 i = 0; i < 146; ++i) {
        in[i * 2] = face.p[kExpressionPoints[i]].x;
        in[i * 2 + 1] = face.p[kExpressionPoints[i]].y;
    }
    if (!expressions_.run(in, threads)) return;
    const std::vector<f32>& v = expressions_.output(0);
    for (u32 i = 0; i < kExpressions && i < v.size(); ++i) face.expression[i] = v[i];
}

bool FaceTracker::follow(const Picture& picture, const Face& previous, Face& out, u32 threads) {
    out = Face{};
    if (!previous.found) return false;
    const f32 c = std::cos(previous.roll * kDeg2Rad), s = std::sin(previous.roll * kDeg2Rad);
    f32 x0 = 1e30f, y0 = 1e30f, x1 = -1e30f, y1 = -1e30f;
    for (u16 i : kOval) {
        const Vec2 q = previous.at(i);
        const f32 x = c * q.x + s * q.y, y = -s * q.x + c * q.y;
        x0 = std::min(x0, x); x1 = std::max(x1, x);
        y0 = std::min(y0, y); y1 = std::max(y1, y);
    }
    const f32 x = 0.5f * (x0 + x1), y = 0.5f * (y0 + y1), side = kLandmarkScale * std::max(x1 - x0, y1 - y0);
    if (!(side > 8.0f) || !landmarks(picture, Vec2{c * x - s * y, s * x + c * y}, side, previous.roll * kDeg2Rad, out, threads)) return false;
    expressions(out, threads);
    return true;
}

bool FaceTracker::track(const Picture& picture, const Face& previous, Face& out, u32 threads) {
    return load() && (follow(picture, previous, out, threads) || detect(picture, out, threads, false));
}

bool FaceTracker::detect(const Picture& picture, Face& out, u32 threads, bool thorough) {
    out = Face{};
    if (!load() || !picture.width()) return false;
    const f32 w = static_cast<f32>(picture.width()), h = static_cast<f32>(picture.height()), full = std::max(w, h), small = std::min(w, h);
    // Da imagem inteira para recortes menores: um rosto pequeno num corpo inteiro
    // só aparece para o detector curto quando o recorte chega perto dele.
    for (u32 pass = 0; pass < (thorough ? 4u : 3u); ++pass) {
        const f32 side = pass == 0 ? full : small / static_cast<f32>(1u << (pass - 1)) * (pass == 1 ? 1.0f : 1.15f);
        std::vector<Box> found;
        const f32 minScore = thorough ? 0.18f : 0.35f;
        if (pass == 0) boxes(picture, Vec2{0.5f * w, 0.5f * h}, side, threads, minScore, found);
        else {
            const u32 nx = std::max(1u, static_cast<u32>(std::ceil(w / side * 1.6f - 0.6f))), ny = std::max(1u, static_cast<u32>(std::ceil(h / side * 1.6f - 0.6f)));
            for (u32 j = 0; j < ny; ++j)
                for (u32 i = 0; i < nx; ++i) {
                    const f32 fx = nx == 1 ? 0.5f * w : 0.5f * side + (w - side) * static_cast<f32>(i) / static_cast<f32>(nx - 1);
                    const f32 fy = ny == 1 ? 0.5f * h : 0.5f * side + (h - side) * static_cast<f32>(j) / static_cast<f32>(ny - 1);
                    boxes(picture, Vec2{fx, fy}, side, threads, minScore, found);
                }
        }
        std::sort(found.begin(), found.end(), [](const Box& a, const Box& b) { return a.score * a.size > b.score * b.size; });
        if (found.size() > 4) found.resize(4);
        for (const Box& b : found) {
            Face first, second;
            if (!landmarks(picture, b.center, kLandmarkScale * b.size, b.angle, first, threads)) continue;
            // Segunda passada no recorte dos próprios pontos: centro e tamanho certos.
            if (follow(picture, first, second, threads)) { out = second; return true; }
        }
    }
    out = Face{};
    return false;
}

// -----------------------------------------------------------------------------

std::array<f32, kPersonClassCount> PersonMap::at(f32 x, f32 y) const noexcept {
    std::array<f32, kPersonClassCount> r{};
    const f32 u = ((x - center.x) / side + 0.5f) * static_cast<f32>(kSize) - 0.5f, v = ((y - center.y) / side + 0.5f) * static_cast<f32>(kSize) - 0.5f;
    if (p.empty() || !(u >= -0.5f && v >= -0.5f && u <= kSize - 0.5f && v <= kSize - 0.5f)) { r[kPersonBackground] = 1.0f; return r; }
    const f32 fx = clampf(u, 0.0f, kSize - 1.0f), fy = clampf(v, 0.0f, kSize - 1.0f);
    const u32 x0 = static_cast<u32>(fx), y0 = static_cast<u32>(fy), x1 = std::min(x0 + 1, kSize - 1), y1 = std::min(y0 + 1, kSize - 1);
    const f32 tx = fx - static_cast<f32>(x0), ty = fy - static_cast<f32>(y0);
    for (u32 k = 0; k < kPersonClassCount; ++k) {
        const auto s = [&](u32 a, u32 b) { return p[(static_cast<usize>(b) * kSize + a) * kPersonClassCount + k]; };
        r[k] = (s(x0, y0) * (1 - tx) + s(x1, y0) * tx) * (1 - ty) + (s(x0, y1) * (1 - tx) + s(x1, y1) * tx) * ty;
    }
    return r;
}

bool PersonSegmenter::load() {
    if (net_.loaded()) return true;
    const ModelData d = model_data(Model::PersonParts);
    return d.data && net_.load(d.data, d.size);
}

bool PersonSegmenter::run(const Picture& picture, Vec2 center, f32 side, PersonMap& out, u32 threads) {
    if (!load() || !picture.width() || !(side > 1.0f)) return false;
    picture.crop(center, side, 0.0f, PersonMap::kSize, -1.0f, 1.0f, false, 1.0f, input_);
    if (!net_.run(input_.data(), threads)) return false;
    out.center = center;
    out.side = side;
    out.p = net_.output(0);
    if (out.p.size() != static_cast<usize>(PersonMap::kSize) * PersonMap::kSize * kPersonClassCount) return false;
    for (usize i = 0; i < out.p.size(); i += kPersonClassCount) {
        f32 top = out.p[i], sum = 0.0f;
        for (u32 k = 1; k < kPersonClassCount; ++k) top = std::max(top, out.p[i + k]);
        for (u32 k = 0; k < kPersonClassCount; ++k) sum += out.p[i + k] = std::exp(out.p[i + k] - top);
        for (u32 k = 0; k < kPersonClassCount; ++k) out.p[i + k] /= sum;
    }
    return true;
}

} // namespace aurea::character
