// =============================================================================
//  Aurea / character / CharacterScan.cpp — ver CharacterScan.hpp.
// =============================================================================
#include "aurea/character/CharacterScan.hpp"

#include "aurea/character/AnimeFace.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <iterator>
#include <thread>

/// Modelos embutidos (cmake/AureaHyperNeural.cmake): `.incbin` no Clang/GCC e
/// tabela hexadecimal no MSVC.
bool aurea_hyper_embedded_lookup(const char* id, const unsigned char** data, std::size_t* size);

namespace aurea::character {
namespace {

u32 worker_count() noexcept { return std::clamp(std::thread::hardware_concurrency(), 1u, 6u); }

/// O rosto achado é o que a pessoa marcou?
bool same_face(const Face& f, const face_rig::Anchors& a, u32 w, u32 h) noexcept {
    const Vec2 c = f.at(1), m{a.face.x * static_cast<f32>(w), a.face.y * static_cast<f32>(h)};
    return std::fabs(c.x - m.x) < a.faceR.x * static_cast<f32>(w) && std::fabs(c.y - m.y) < a.faceR.y * static_cast<f32>(h);
}

} // namespace

ModelData model_data(Model model) {
    static constexpr const char* kIds[] = {"../character/face-detector.tnet", "../character/face-landmarks.tnet",
                                           "../character/face-blendshapes.tnet", "../character/person-parts.tnet",
                                           "../character/anime-landmarks.tnet", "../character/anime-face.casc"};
    const unsigned char* data = nullptr;
    std::size_t size = 0;
    if (!aurea_hyper_embedded_lookup(kIds[static_cast<usize>(model)], &data, &size)) return {};
    return ModelData{data, size};
}

namespace {

/// O rosto de gente (redes do MediaPipe). Com `hint`, o da pessoa marcada.
bool find_person(const u8* rgba, u32 w, u32 h, const Picture& picture, const face_rig::Anchors* hint, Face& out, u32 threads) {
    FaceTracker tracker;
    if (!tracker.load()) return false;
    Face face;
    if (tracker.detect(picture, face, threads, true) && (!hint || same_face(face, *hint, w, h))) {
        out = face;
        return true;
    }
    if (!hint) return false;
    // Outra pessoa na imagem: procura só em volta do rosto marcado.
    const f32 rx = hint->faceR.x * static_cast<f32>(w), ry = hint->faceR.y * static_cast<f32>(h), r = 2.0f * std::max(rx, ry);
    const f32 cx = hint->face.x * static_cast<f32>(w), cy = hint->face.y * static_cast<f32>(h);
    const i32 x0 = std::clamp(static_cast<i32>(cx - r), 0, static_cast<i32>(w)), x1 = std::clamp(static_cast<i32>(cx + r), 0, static_cast<i32>(w));
    const i32 y0 = std::clamp(static_cast<i32>(cy - r), 0, static_cast<i32>(h)), y1 = std::clamp(static_cast<i32>(cy + r), 0, static_cast<i32>(h));
    if (x1 - x0 < 16 || y1 - y0 < 16) return false;
    Picture part;
    part.assign(rgba + (static_cast<usize>(y0) * w + static_cast<usize>(x0)) * 4, static_cast<u32>(x1 - x0), static_cast<u32>(y1 - y0), w * 4);
    if (!tracker.detect(part, face, threads, true)) return false;
    for (Vec3& p : face.p) { p.x += static_cast<f32>(x0); p.y += static_cast<f32>(y0); }
    if (!same_face(face, *hint, w, h)) return false;
    out = face;
    return true;
}

void frame_of(const Face& face, Vec2& center, f32& size) {
    const Vec2 top = face.at(10), chin = face.at(152), left = face.at(234), right = face.at(454);
    size = std::max(std::hypot(top.x - chin.x, top.y - chin.y), std::hypot(left.x - right.x, left.y - right.y));
    center = Vec2{0.25f * (left.x + right.x + top.x + chin.x), 0.5f * (top.y + chin.y)};
}

/// A rede de partes em volta do rosto. Num desenho o recorte fechado às vezes a
/// engana (vê só fundo): aí vale o enquadramento em que ela melhor vê alguém ali.
bool segment(PersonSegmenter& segmenter, const Picture& picture, const Face& face, PersonMap& map, u32 threads) {
    Vec2 center;
    f32 size = 0.0f;
    frame_of(face, center, size);
    if (!(size > 8.0f) || !segmenter.run(picture, center, 3.6f * size, map, threads)) return false;
    if (!face.drawn) return true;
    const auto lost = [&](const PersonMap& m) {
        f32 sum = 0.0f;
        for (i32 y = -5; y <= 5; ++y)
            for (i32 x = -5; x <= 5; ++x) sum += m.at(center.x + 0.07f * size * static_cast<f32>(x), center.y + 0.08f * size * static_cast<f32>(y))[kPersonBackground];
        return sum / 121.0f;
    };
    f32 best = lost(map);
    for (const f32 k : {5.0f, 7.0f}) {
        if (best < 0.15f) break;
        PersonMap wide;
        if (!segmenter.run(picture, center, k * size, wide, threads)) return false;
        best = std::min(best, lost(wide));
        // Cada enquadramento vê um pedaço: fica o que enxergou alguém em cada ponto.
        for (u32 y = 0; y < PersonMap::kSize; ++y)
            for (u32 x = 0; x < PersonMap::kSize; ++x) {
                const f32 step = wide.side / static_cast<f32>(PersonMap::kSize);
                const auto before = map.at(wide.center.x - 0.5f * wide.side + (static_cast<f32>(x) + 0.5f) * step,
                                           wide.center.y - 0.5f * wide.side + (static_cast<f32>(y) + 0.5f) * step);
                f32* now = &wide.p[(static_cast<usize>(y) * PersonMap::kSize + x) * kPersonClassCount];
                if (before[kPersonBackground] < now[kPersonBackground]) std::copy(before.begin(), before.end(), now);
            }
        map = std::move(wide);
    }
    return true;
}

/// O rosto da imagem e a rede de partes em volta dele.
///
/// Gente ou desenho? A rede de rostos de gente também "acha" joelho e manga num
/// desenho; só vale quando a rede de PARTES vê pele de verdade ali. Senão quem
/// manda é o detector de anime, e por último o que a pessoa marcou.
bool locate(const u8* rgba, u32 w, u32 h, const face_rig::Anchors* hint, Face& out, PersonMap& nearMap) {
    if (!rgba || w < 16 || h < 16) return false;
    const u32 threads = worker_count();
    Picture picture;
    picture.assign(rgba, w, h);
    PersonSegmenter segmenter;
    if (!segmenter.load()) return false;
    const auto parts = [&](const Face& face, PersonMap& map) {
        return segment(segmenter, picture, face, map, threads);
    };
    Face person;
    f32 real = 0.0f;
    Vec3 seed{};
    if (find_person(rgba, w, h, picture, hint, person, threads)) {
        Vec2 c;
        f32 size = 0.0f;
        frame_of(person, c, size);
        seed = Vec3{c.x, c.y, size};
    }
    if (seed.z > 0.0f && parts(person, nearMap)) {
        static constexpr u16 kCheeks[] = {50, 280, 101, 330, 205, 425, 4, 152, 9, 151};
        for (u16 i : kCheeks) real += nearMap.at(person.p[i].x, person.p[i].y)[kPersonFace] / static_cast<f32>(std::size(kCheeks));
        if (real > 0.6f) { out = person; return true; }
    }
    AnimeFaceFinder finder;
    AnimeFace drawn;
    if (finder.find(picture, hint, drawn, threads, seed)) {
        const Face face = face_from_anime(drawn);
        if (face.found && parts(face, nearMap)) { out = face; return true; }
    }
    if (real > 0.35f && parts(person, nearMap)) { out = person; return true; }
    if (!hint) return false;
    const Face marked = face_from_marks(*hint, w, h);
    if (!marked.found || !parts(marked, nearMap)) return false;
    out = marked;
    return true;
}

} // namespace

bool find_face(const u8* rgba, u32 w, u32 h, const face_rig::Anchors* hint, Face& out) {
    PersonMap map;
    return locate(rgba, w, h, hint, out, map);
}

Vec2 Upright::from_image(Vec2 p, u32 w, u32 h) const noexcept {
    const f32 c = std::cos(angle), s = std::sin(angle), x = p.x - 0.5f * static_cast<f32>(w), y = p.y - 0.5f * static_cast<f32>(h);
    return Vec2{c * x + s * y + 0.5f * static_cast<f32>(width), -s * x + c * y + 0.5f * static_cast<f32>(height)};
}

namespace {

/// Gira a imagem (Catmull-Rom, alfa pré-multiplicado). Fora de uma imagem opaca
/// continua a borda dela; fora de um recorte transparente, transparente.
void turn_upright(const u8* rgba, u32 w, u32 h, f32 angle, Upright& out) {
    const f32 c = std::cos(angle), s = std::sin(angle), fw = static_cast<f32>(w), fh = static_cast<f32>(h);
    out.angle = angle;
    out.width = static_cast<u32>(std::ceil(std::fabs(c) * fw + std::fabs(s) * fh));
    out.height = static_cast<u32>(std::ceil(std::fabs(s) * fw + std::fabs(c) * fh));
    out.rgba.assign(static_cast<usize>(out.width) * out.height * 4, 0);
    bool opaque = true;
    for (usize i = 0; i < static_cast<usize>(w) * h && opaque; ++i) opaque = rgba[i * 4 + 3] > 250;
    const i32 W = static_cast<i32>(w), H = static_cast<i32>(h);
    const auto kernel = [](f32 t, f32 k[4]) {
        k[0] = ((-0.5f * t + 1.0f) * t - 0.5f) * t;
        k[1] = (1.5f * t - 2.5f) * t * t + 1.0f;
        k[2] = ((-1.5f * t + 2.0f) * t + 0.5f) * t;
        k[3] = (0.5f * t - 0.5f) * t * t;
    };
    for (u32 y = 0; y < out.height; ++y)
        for (u32 x = 0; x < out.width; ++x) {
            const f32 dx = static_cast<f32>(x) + 0.5f - 0.5f * static_cast<f32>(out.width), dy = static_cast<f32>(y) + 0.5f - 0.5f * static_cast<f32>(out.height);
            const f32 u = c * dx - s * dy + 0.5f * fw - 0.5f, v = s * dx + c * dy + 0.5f * fh - 0.5f;
            if (!opaque && (u < -2.0f || v < -2.0f || u > fw + 1.0f || v > fh + 1.0f)) continue;
            const i32 ix = static_cast<i32>(std::floor(u)), iy = static_cast<i32>(std::floor(v));
            f32 kx[4], ky[4], sum[4] = {};
            kernel(u - static_cast<f32>(ix), kx);
            kernel(v - static_cast<f32>(iy), ky);
            for (i32 j = 0; j < 4; ++j)
                for (i32 i = 0; i < 4; ++i) {
                    i32 px = ix + i - 1, py = iy + j - 1;
                    if (px < 0 || py < 0 || px >= W || py >= H) {
                        if (!opaque) continue;
                        px = std::clamp(px, 0, W - 1);
                        py = std::clamp(py, 0, H - 1);
                    }
                    const u8* q = rgba + (static_cast<usize>(py) * w + static_cast<usize>(px)) * 4;
                    const f32 k = kx[i] * ky[j], a = static_cast<f32>(q[3]) / 255.0f;
                    for (u32 m = 0; m < 3; ++m) sum[m] += k * a * static_cast<f32>(q[m]);
                    sum[3] += k * a;
                }
            if (sum[3] < 1.0f / 512.0f) continue;
            u8* o = &out.rgba[(static_cast<usize>(y) * out.width + x) * 4];
            for (u32 m = 0; m < 3; ++m) o[m] = static_cast<u8>(std::clamp(sum[m] / sum[3] + 0.5f, 0.0f, 255.0f));
            o[3] = opaque ? 255 : static_cast<u8>(std::clamp(sum[3] * 255.0f + 0.5f, 0.0f, 255.0f));
        }
}

} // namespace

bool scan_character(const u8* rgba, u32 w, u32 h, const face_rig::Anchors* hint, face_rig::PartLabels& labels,
                    face_rig::Anchors& anchors, face_rig::SplitProgress progress, void* ctx, Upright* upright) {
    Face face;
    PersonMap nearMap, farMap;
    if (!locate(rgba, w, h, hint, face, nearMap)) return false;
    if (upright) *upright = Upright{};
    if (const f32 roll = std::fabs(face.roll); upright && roll > 9.0f && roll < 80.0f) {
        turn_upright(rgba, w, h, face.roll * kDeg2Rad, *upright);
        for (Vec3& p : face.p) { const Vec2 q = upright->from_image(Vec2{p.x, p.y}, w, h); p.x = q.x; p.y = q.y; }
        face.roll = 0.0f;
        rgba = upright->rgba.data();
        w = upright->width;
        h = upright->height;
        Picture picture;
        picture.assign(rgba, w, h);
        PersonSegmenter segmenter;
        if (!segmenter.load() || !segment(segmenter, picture, face, nearMap, worker_count())) return false;
    }
    if (progress) progress(ctx, 0.15f);
    Vec2 center;
    f32 size = 0.0f;
    frame_of(face, center, size);
    // O quadro de perto alcança 1.8 do rosto para cada lado: passou disso, a rede
    // olha também a imagem inteira (senão o corpo acabava numa linha reta).
    const f32 full = static_cast<f32>(std::max(w, h));
    const f32 reach = std::max({center.x, static_cast<f32>(w) - center.x, center.y, static_cast<f32>(h) - center.y});
    if (reach > 1.4f * size) {
        PersonSegmenter segmenter;
        Picture picture;
        picture.assign(rgba, w, h);
        if (segmenter.load()) (void)segmenter.run(picture, Vec2{0.5f * static_cast<f32>(w), 0.5f * static_cast<f32>(h)}, full, farMap, worker_count());
    }
    if (progress) progress(ctx, 0.25f);
    struct Stage { face_rig::SplitProgress call; void* ctx; } stage{progress, ctx};
    AnimeParts parts;
    if (face.drawn) (void)read_anime_parts(rgba, w, h, face, parts, worker_count());
#if defined(AUREA_PLATFORM_HOST)
    // Bancada do PC: o mapa de partes vem de um arquivo (centro, lado e 14 planos por vista).
    if (const char* path = std::getenv("AUREA_PARTS_MAP"); path && face.drawn)
        if (FILE* f = std::fopen(path, "rb")) {
            for (AnimeMap* m : {&parts.whole, &parts.head}) {
                f32 head[3];
                std::vector<f32> v(static_cast<usize>(AnimeMap::kSize) * AnimeMap::kSize * kAnimeClassCount);
                if (std::fread(head, 4, 3, f) != 3 || std::fread(v.data(), 4, v.size(), f) != v.size()) break;
                m->center = Vec2{head[0], head[1]};
                m->side = head[2];
                m->p = std::move(v);
            }
            std::fclose(f);
        }
#endif
    Trace trace;
    if (!trace_character(rgba, w, h, face, nearMap, farMap, trace,
                         progress ? +[](void* p, f32 v) noexcept { const Stage& s = *static_cast<Stage*>(p); s.call(s.ctx, 0.25f + 0.75f * v); } : nullptr, &stage, &parts))
        return false;
    anchors = trace.anchors;
    labels = labels_from_trace(std::move(trace));
    return true;
}

} // namespace aurea::character
