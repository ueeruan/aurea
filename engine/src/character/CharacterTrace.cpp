// Aurea / character / CharacterTrace.cpp — ver o cabeçalho.
#include "aurea/character/CharacterTrace.hpp"

#include "TraceTools.hpp"

#include <array>
#include <initializer_list>
#include <cstdio>
#include <cstdlib>

namespace aurea::character {

using namespace face_rig;
using namespace trace;

namespace {
constexpr u8 kNone = 255;
}

face_rig::Anchors anchors_from_face(const Face& f, u32 w, u32 h) noexcept {
    Anchors a;
    const f32 iw = 1.0f / static_cast<f32>(std::max(w, 1u)), ih = 1.0f / static_cast<f32>(std::max(h, 1u));
    const auto bounds = [&](const auto& ring, Vec2& c, Vec2& r) {
        f32 x0 = 1e30f, y0 = 1e30f, x1 = -1e30f, y1 = -1e30f;
        for (u16 i : ring) { const Vec2 q = f.at(i); x0 = std::min(x0, q.x); x1 = std::max(x1, q.x); y0 = std::min(y0, q.y); y1 = std::max(y1, q.y); }
        c = Vec2{0.5f * (x0 + x1) * iw, 0.5f * (y0 + y1) * ih};
        r = Vec2{0.5f * (x1 - x0) * iw, 0.5f * (y1 - y0) * ih};
    };
    bounds(face_oval(), a.face, a.faceR);
    for (u32 e = 0; e < 2; ++e) {
        bounds(eye_ring(e), a.eye[e], a.eyeR[e]);
        a.eyeR[e].y = std::max(a.eyeR[e].y, 0.22f * a.eyeR[e].x * static_cast<f32>(w) * ih);
    }
    bounds(lips_ring(), a.mouth, a.mouthR);
    const Vec2 chin = f.at(152), top = f.at(10);
    const Vec2 up{top.x - chin.x, top.y - chin.y};
    a.neck = Vec2{(chin.x - 0.03f * up.x) * iw, (chin.y - 0.03f * up.y) * ih};
    a.hairTop = Vec2{(top.x + 0.35f * up.x) * iw, std::max((top.y + 0.35f * up.y) * ih, 0.0f)};
    return a;
}

bool trace_character(const u8* rgba, u32 w, u32 h, const Face& face, const PersonMap& nearMap, const PersonMap& farMap,
                     Trace& out, face_rig::SplitProgress progress, void* ctx, const AnimeParts* parts) {
    out = Trace{};
    if (!rgba || w < 16 || h < 16 || !face.found) return false;
    const auto report = [&](f32 v) { if (progress) progress(ctx, v); };
    const usize n = static_cast<usize>(w) * h;
    const i32 W = static_cast<i32>(w), H = static_cast<i32>(h);
    out.width = w;
    out.height = h;

    // --- O rosto: sistema próprio (u para o lado, v do alto da testa ao queixo). ---
    std::vector<Vec2> oval, eye[2], lips;
    for (u16 i : face_oval()) oval.push_back(face.at(i));
    for (u32 e = 0; e < 2; ++e) for (u16 i : eye_ring(e)) eye[e].push_back(face.at(i));
    for (u16 i : lips_ring()) lips.push_back(face.at(i));
    const Vec2 chin = face.at(152), top = face.at(10);
    const f32 halfH = std::max(0.5f * std::hypot(chin.x - top.x, chin.y - top.y), 4.0f);
    const Vec2 dv{(chin.x - top.x) / (2.0f * halfH), (chin.y - top.y) / (2.0f * halfH)}, du{dv.y, -dv.x};
    const Vec2 mid{0.5f * (chin.x + top.x), 0.5f * (chin.y + top.y)};
    f32 uLo = 0.0f, uHi = 0.0f;
    for (const Vec2& p : oval) {
        const f32 u = (p.x - mid.x) * du.x + (p.y - mid.y) * du.y;
        uLo = std::min(uLo, u);
        uHi = std::max(uHi, u);
    }
    const f32 halfW = std::max(0.5f * (uHi - uLo), 4.0f), uMid = 0.5f * (uLo + uHi);
    const auto face_uv = [&](f32 x, f32 y) {
        const f32 dx = x - mid.x, dy = y - mid.y;
        return Vec2{(dx * du.x + dy * du.y - uMid) / halfW, (dx * dv.x + dy * dv.y) / halfH};
    };
    // Elipse do olho (a de desenho é bem maior que a dos pontos).
    Vec2 eyeC[2]{}, eyeE[2]{};
    for (u32 e = 0; e < 2; ++e) {
        for (const Vec2& q : eye[e]) eyeC[e] = eyeC[e] + q * (1.0f / static_cast<f32>(eye[e].size()));
        f32 rx = 0.0f, ry = 0.0f;
        for (const Vec2& q : eye[e]) { rx = std::max(rx, std::fabs(q.x - eyeC[e].x)); ry = std::max(ry, std::fabs(q.y - eyeC[e].y)); }
        eyeE[e] = Vec2{std::max(rx, 1.0f), std::max(ry, 1.0f)};
    }
    const auto eye_zone = [&](f32 x, f32 y, f32 wide = 1.0f) {
        f32 best = 1e9f;
        for (u32 e = 0; e < 2; ++e) {
            const f32 rx = eyeE[e].x * wide, up = face.drawn ? 1.4f * eyeE[e].y * wide : std::max(1.5f * rx, 1.8f * eyeE[e].y),
                      down = face.drawn ? 1.15f * eyeE[e].y * wide : std::max(1.15f * rx, 1.4f * eyeE[e].y);
            best = std::min(best, std::hypot((x - eyeC[e].x) / (1.15f * rx), (y - eyeC[e].y) / (y < eyeC[e].y ? up : down)));
        }
        return best;
    };
    const f32 unit = halfW / 100.0f;   // 1 = um rosto de 200 px de largura
    out.chinY = chin.y;
    out.anchors = anchors_from_face(face, w, h);

    // --- Cor, transparência e traço. ---
    std::vector<Lab> lab(n);
    std::vector<u8> vis(n, 1);
    usize clear = 0;
    for (usize i = 0; i < n; ++i) {
        const u8* p = rgba + i * 4;
        if (p[3] < 8) { vis[i] = 0; ++clear; }
        lab[i] = vis[i] ? to_lab(p[0], p[1], p[2]) : Lab{100.0f, 0.0f, 0.0f};
    }
    out.cutout = clear * 50 > n;
    std::vector<u8> plain;   // fundo de uma cor só: 1 = fundo
    // Foto ou desenho: numa foto a rede reconhece a pele nas bochechas; no desenho ela vê "roupa".
    f32 photo = 0.0f;
    {
        const u16 cheeks[] = {50, 280, 101, 330, 205, 425, 4, 152, 9, 151};
        for (u16 i : cheeks) photo += nearMap.at(face.p[i].x, face.p[i].y)[kPersonFace] / static_cast<f32>(std::size(cheeks));
        photo = face.drawn ? 0.0f : sstep(0.45f, 0.8f, photo);   // o detector de desenho já decidiu
    }
    out.drawing = photo < 0.5f;
    if (out.drawing && !out.cutout) {
        // Desenho sobre um fundo LISO: o fundo é o que a borda da imagem alcança sem
        // mudar de cor. Vale mais que a rede de gente, que não conhece corpo de anime.
        std::vector<usize> rim;
        for (u32 x = 0; x < w; ++x) rim.push_back(x);
        for (u32 y = 1; y < h; ++y) { rim.push_back(static_cast<usize>(y) * w); rim.push_back(static_cast<usize>(y) * w + w - 1); }
        std::array<std::vector<f32>, 3> ch;
        for (usize i : rim) { ch[0].push_back(lab[i].l); ch[1].push_back(lab[i].a); ch[2].push_back(lab[i].b); }
        const auto mid2 = [](std::vector<f32>& v) { std::nth_element(v.begin(), v.begin() + static_cast<std::ptrdiff_t>(v.size() / 2), v.end()); return v[v.size() / 2]; };
        const Lab base{mid2(ch[0]), mid2(ch[1]), mid2(ch[2])};
        std::vector<f32> off;
        for (usize i : rim) { const f32 d = dist(lab[i], base, 1.0f); if (d < 6.0f) off.push_back(d); }
        if (off.size() * 10 > rim.size() * 7) {
            std::nth_element(off.begin(), off.begin() + static_cast<std::ptrdiff_t>(off.size() * 19 / 20), off.end());
            const f32 limit = clampf(1.6f * off[off.size() * 19 / 20] + 0.8f, 1.4f, 7.0f);
            plain.assign(n, 0);
            std::vector<usize> queue;
            for (usize i : rim) if (!plain[i] && dist(lab[i], base, 1.0f) < limit) { plain[i] = 1; queue.push_back(i); }
            for (usize k = 0; k < queue.size(); ++k) {
                const usize i = queue[k];
                const u32 x = static_cast<u32>(i % w);
                const auto go = [&](usize q) { if (!plain[q] && dist(lab[q], base, 1.0f) < limit) { plain[q] = 1; queue.push_back(q); } };
                if (x) go(i - 1);
                if (x + 1 < w) go(i + 1);
                if (i >= w) go(i - w);
                if (i + w < n) go(i + w);
            }
            // Vazou para dentro do rosto: a cor do fundo é a do personagem, não serve.
            usize leak = 0, all = 0;
            for (usize i = 0; i < n; ++i) {
                if (!inside(oval, static_cast<f32>(i % w) + 0.5f, static_cast<f32>(i / w) + 0.5f)) continue;
                ++all;
                leak += plain[i];
            }
            if (queue.size() * 20 < n || leak * 50 > all) plain.clear();
            else {
                // A borda suja (compressão, meio-tom) ainda é fundo: come até 3 px parecidos.
                std::vector<usize> rimNow = queue, rimNext;
                for (u32 round = 0; round < 3; ++round) {
                    rimNext.clear();
                    for (usize i : rimNow) {
                        const u32 x = static_cast<u32>(i % w);
                        const auto go = [&](usize q) { if (!plain[q] && dist(lab[q], base, 1.0f) < 13.0f) { plain[q] = 1; rimNext.push_back(q); } };
                        if (x) go(i - 1);
                        if (x + 1 < w) go(i + 1);
                        if (i >= w) go(i - w);
                        if (i + w < n) go(i + w);
                    }
                    rimNow.swap(rimNext);
                }
                // Cisco solto no fundo não é do personagem.
                std::vector<u8> seen(n, 0);
                std::vector<usize> speck;
                for (usize s0 = 0; s0 < n; ++s0) {
                    if (plain[s0] || seen[s0]) continue;
                    speck.assign(1, s0);
                    seen[s0] = 1;
                    for (usize k = 0; k < speck.size(); ++k) {
                        const usize i = speck[k];
                        const u32 x = static_cast<u32>(i % w);
                        const auto go = [&](usize q) { if (!plain[q] && !seen[q]) { seen[q] = 1; speck.push_back(q); } };
                        if (x) go(i - 1);
                        if (x + 1 < w) go(i + 1);
                        if (i >= w) go(i - w);
                        if (i + w < n) go(i + w);
                    }
                    if (static_cast<f32>(speck.size()) < 0.004f * halfW * halfW) for (usize i : speck) plain[i] = 1;
                }
                for (usize i = 0; i < n; ++i) if (plain[i]) { vis[i] = 0; lab[i] = Lab{100.0f, 0.0f, 0.0f}; }
                out.cutout = true;
            }
        }
    }
    const auto person = [&](f32 x, f32 y) {
        const f32 k = std::max(std::fabs(x - nearMap.center.x), std::fabs(y - nearMap.center.y)) / std::max(0.5f * nearMap.side, 1.0f);
        const f32 t = farMap.p.empty() ? 1.0f : 1.0f - sstep(0.82f, 0.98f, k);
        std::array<f32, kPersonClassCount> a{};
        if (t > 0.0f) a = nearMap.at(x, y);
        if (t < 1.0f) { const auto b = farMap.at(x, y); for (u32 c = 0; c < kPersonClassCount; ++c) a[c] = a[c] * t + b[c] * (1.0f - t); }
        return a;
    };
    std::vector<f32>& line = out.line;
    line.assign(n, 0.0f);
    if (out.drawing) {
        std::vector<f32> closed(n);
        for (usize i = 0; i < n; ++i) closed[i] = lab[i].l;
        const i32 r = std::clamp(static_cast<i32>(std::lround(1.8f * unit)), 1, 9);
        extreme(closed, w, h, r, true);
        extreme(closed, w, h, r, false);
        for (usize i = 0; i < n; ++i) line[i] = vis[i] ? sstep(7.0f, 18.0f, closed[i] - lab[i].l) : 0.0f;
        // Contorno grosso (adesivo, chibi): preto, e some num fechamento maior. Longe dos olhos.
        for (usize i = 0; i < n; ++i) closed[i] = lab[i].l;
        const i32 wide = std::clamp(static_cast<i32>(std::lround(7.0f * unit)), 3, 30);
        extreme(closed, w, h, wide, true);
        extreme(closed, w, h, wide, false);
        for (usize i = 0; i < n; ++i) {
            if (!vis[i] || lab[i].l > 30.0f || closed[i] - lab[i].l < 30.0f) continue;
            if (eye_zone(static_cast<f32>(i % w) + 0.5f, static_cast<f32>(i / w) + 0.5f, 1.5f) > 1.0f) line[i] = std::max(line[i], sstep(30.0f, 45.0f, closed[i] - lab[i].l));
        }
    }
    report(0.08f);

    const f32 cell = std::max(5.0f * std::pow(std::max(unit, 0.6f), 0.8f), 4.0f);
    const Super sp = superpixels(lab, vis, line, w, h, cell, out.drawing ? 6.0f : 10.0f);
    const u32 N = sp.count;
    // Num desenho, a rede que conhece partes de personagem diz a matéria de cada lugar.
    bool taught = out.drawing && parts && !parts->empty();
    if (taught) {
        // Conferência com os pontos do rosto: roupa ou fundo na testa e nas bochechas é a
        // rede perdida (um desenho muito fora do comum). Aí ela não opina.
        f32 all = 0.0f, lost = 0.0f;
        const f32 step = std::max(0.05f * halfW, 1.0f);
        for (f32 y = 0.0f; y < static_cast<f32>(h); y += step)
            for (f32 x = 0.0f; x < static_cast<f32>(w); x += step) {
                if (signed_distance(oval, x, y) > -0.06f * halfW) continue;
                const auto a = parts->at(x, y);
                all += 1.0f;
                lost += a[kAnimeBackground] + a[kAnimeClothes] + a[kAnimeLegs] + a[kAnimeObject];
            }
        taught = lost < 0.22f * std::max(all, 1.0f);
        if (std::getenv("AUREA_TRACE")) std::fprintf(stderr, "partes: %.2f do rosto perdido, %s\n", static_cast<f64>(lost / std::max(all, 1.0f)), taught ? "vale" : "nao vale");
    }
    std::vector<std::array<f32, kAnimeClassCount>> seen14(taught ? N : 0, std::array<f32, kAnimeClassCount>{});
    std::vector<u8> spVis(N, 0);
    std::vector<std::array<f32, kPersonClassCount>> net(N, std::array<f32, kPersonClassCount>{});
    for (usize i = 0; i < n; ++i) {
        const u32 j = sp.id[i];
        if (vis[i]) spVis[j] = 1;
        const auto p = person(static_cast<f32>(i % w) + 0.5f, static_cast<f32>(i / w) + 0.5f);
        for (u32 c = 0; c < kPersonClassCount; ++c) net[j][c] += p[c];
        if (taught) {
            const auto a = parts->at(static_cast<f32>(i % w) + 0.5f, static_cast<f32>(i / w) + 0.5f);
            for (u32 c = 0; c < kAnimeClassCount; ++c) seen14[j][c] += a[c];
        }
    }
    for (u32 j = 0; taught && j < N; ++j) for (f32& v : seen14[j]) v /= std::max(sp.area[j], 1.0f);
    std::vector<Vec2> uv(N);
    std::vector<f32> ovalD(N), featD(N);
    for (u32 j = 0; j < N; ++j) {
        for (f32& v : net[j]) v /= std::max(sp.area[j], 1.0f);
        const Vec2 c = sp.center[j];
        uv[j] = face_uv(c.x, c.y);
        ovalD[j] = signed_distance(oval, c.x, c.y) / halfW;
        featD[j] = std::min({signed_distance(eye[0], c.x, c.y), signed_distance(eye[1], c.x, c.y), signed_distance(lips, c.x, c.y)}) / halfW;
    }
    report(0.22f);

    // --- Modelos de cor, do próprio personagem. ---
    const auto pixels_where = [&](const auto& test) {
        std::vector<Lab> s;
        std::vector<u8> ok(N);
        for (u32 j = 0; j < N; ++j) ok[j] = spVis[j] && test(j);
        for (usize i = 0; i < n; ++i) if (ok[sp.id[i]] && line[i] < 0.3f) s.push_back(lab[i]);
        return s;
    };
    // Com a rede, cada cor é aprendida só na parte certa: o branco de um olho enorme não
    // ensina pele, e a testa entre as mechas não ensina cabelo.
    const auto seen_as = [&](u32 j, std::initializer_list<u32> which) {
        f32 v = 0.0f;
        if (taught) for (const u32 c : which) v += seen14[j][c];
        return v;
    };
    Palette skin;
    {
        std::vector<Lab> s;
        if (taught) s = pixels_where([&](u32 j) { return ovalD[j] < -0.04f && uv[j].y > -0.6f && seen_as(j, {kAnimeFace}) > 0.75f; });
        if (s.size() < 200) s = pixels_where([&](u32 j) { return ovalD[j] < -0.08f && uv[j].y > 0.0f && featD[j] > 0.10f && seen_as(j, {kAnimeEyes, kAnimeMouth, kAnimeHair, kAnimeGlasses}) < 0.4f; });
        if (s.size() < 30) s = pixels_where([&](u32 j) { return ovalD[j] < -0.08f && uv[j].y > 0.0f && featD[j] > 0.10f; });
        if (s.size() < 30) return false;
        const auto med = [&](f32 Lab::* m) {
            std::vector<f32> v;
            for (const Lab& p : s) v.push_back(p.*m);
            std::nth_element(v.begin(), v.begin() + static_cast<std::ptrdiff_t>(v.size() / 2), v.end());
            return v[v.size() / 2];
        };
        const Lab base{med(&Lab::l), med(&Lab::a), med(&Lab::b)};
        std::vector<Lab> k;
        for (const Lab& p : s) if (dist(p, base, 0.25f) < 22.0f) k.push_back(p);
        skin = palette(k, 4, 0.04f);
        // Pele na sombra (pescoço sob o queixo): mesma família de cor, mais escura.
        const std::vector<Lab> neck = pixels_where([&](u32 j) { return uv[j].y > 1.04f && uv[j].y < 1.35f && std::fabs(uv[j].x) < 0.35f && seen_as(j, {kAnimeHair, kAnimeClothes}) < 0.5f; });
        std::vector<Lab> shade;
        const f32 hue = std::atan2(base.b, base.a), chroma = std::hypot(base.a, base.b);
        for (const Lab& p : neck) {
            f32 dh = std::fabs(std::atan2(p.b, p.a) - hue);
            dh = std::min(dh, 2.0f * kPi - dh);
            if (p.l > 0.55f * base.l && p.l < base.l + 4.0f && std::hypot(p.a, p.b) > 0.6f * chroma && dh < 0.75f) shade.push_back(p);
        }
        if (shade.size() > neck.size() / 8) {
            const Palette q = palette(shade, 2, 0.2f);
            skin.c.insert(skin.c.end(), q.c.begin(), q.c.end());
            skin.w.insert(skin.w.end(), q.w.begin(), q.w.end());
        }
    }
    if (skin.empty()) return false;
    const auto background = [&](u32 j) { return out.cutout ? 0.0f : net[j][kPersonBackground]; };
    Palette hair, clothes, back;
    {
        // A coroa da cabeça: do alto da testa para cima, dentro do personagem. Só
        // vale a cor que aparece dos DOIS lados (laço e presilha ficam de fora).
        const auto crown = [&](f32 sign) {
            return pixels_where([&](u32 j) {
                const Vec2 q = uv[j];
                const f32 r = std::hypot(q.x, q.y);
                return q.x * sign >= 0.0f && q.y < -0.35f && r > 0.95f && r < 1.75f && std::fabs(q.x) < 1.25f && background(j) < 0.35f
                    && skin.distance(sp.color[j]) > 9.0f && (!taught || seen_as(j, {kAnimeHair}) > 0.4f);
            });
        };
        const std::vector<Lab> side[2] = {crown(-1.0f), crown(1.0f)};
        std::vector<Lab> both = side[0];
        both.insert(both.end(), side[1].begin(), side[1].end());
        const Palette all = palette(both, 8, 0.02f);
        std::vector<f32> share[2];
        for (u32 e = 0; e < 2; ++e) {
            share[e].assign(all.c.size(), 0.0f);
            for (const Lab& q : side[e]) {
                usize b = 0;
                for (usize c = 1; c < all.c.size(); ++c) if (dist(q, all.c[c]) < dist(q, all.c[b])) b = c;
                if (!all.c.empty()) share[e][b] += 1.0f / static_cast<f32>(side[e].size());
            }
        }
        // Cabelo de duas cores: se as cores comuns quase não cobrem um dos lados, a
        // cor que sobra ali é cabelo também (um laço nunca toma o lado inteiro).
        f32 common[2] = {};
        for (usize c = 0; c < all.c.size(); ++c) {
            const f32 lo = std::min(share[0][c], share[1][c]), hi = std::max(share[0][c], share[1][c]);
            if (lo > 0.03f && lo > 0.22f * hi) for (u32 e = 0; e < 2; ++e) common[e] += share[e][c];
        }
        for (usize c = 0; c < all.c.size(); ++c) {
            const f32 lo = std::min(share[0][c], share[1][c]), hi = std::max(share[0][c], share[1][c]);
            const bool oneSided = side[0].size() < 60 || side[1].size() < 60;
            const bool dyed = out.drawing && ((common[0] < 0.5f && share[0][c] > 0.08f) || (common[1] < 0.5f && share[1][c] > 0.08f));
            if (dyed || (oneSided ? hi > 0.08f : lo > 0.03f && lo > 0.22f * hi)) { hair.c.push_back(all.c[c]); hair.w.push_back(all.w[c]); }
        }
        // A franja em cima da testa é cabelo com certeza, mesmo com uma cor só daquele
        // lado (cabelo de duas cores, degradê).
        if (out.drawing) {
            const std::vector<Lab> bangs = pixels_where([&](u32 j) {
                const Vec2 q = uv[j];
                return ovalD[j] < -0.04f && q.y < -0.25f && q.y > -1.05f && skin.distance(sp.color[j]) > 11.0f && eye_zone(sp.center[j].x, sp.center[j].y) > 1.15f && (!taught || seen_as(j, {kAnimeHair}) > 0.5f);
            });
            const Lab base = skin.c[0];
            const f32 chroma = std::hypot(base.a, base.b);
            if (bangs.size() > 60) {
                const Palette more = palette(bangs, 5, 0.1f);
                for (usize c = 0; c < more.c.size(); ++c) {
                    const Lab& q = more.c[c];
                    f32 dh = std::fabs(std::atan2(q.b, q.a) - std::atan2(base.b, base.a));
                    dh = std::min(dh, 2.0f * kPi - dh);
                    const bool shade = dh < 0.45f && std::hypot(q.a, q.b) < 1.8f * chroma && q.l > 0.62f * base.l;   // pele na sombra
                    if (!shade && (hair.empty() || hair.distance(q) > 5.0f)) { hair.c.push_back(q); hair.w.push_back(0.5f * more.w[c]); }
                }
            }
        }
        // Num cabelo claro, a tinta preta do contorno não é cor de cabelo: senão a
        // meia, a calça e a bota pretas viravam cabelo.
        if (out.drawing) {
            f32 light = 0.0f, all = 0.0f;
            for (usize c = 0; c < hair.c.size(); ++c) { all += hair.w[c]; if (hair.c[c].l > 40.0f) light += hair.w[c]; }
            if (light > 0.6f * all)
                for (usize c = hair.c.size(); c-- > 0;)
                    if (hair.c[c].l < 24.0f) { hair.c.erase(hair.c.begin() + static_cast<std::ptrdiff_t>(c)); hair.w.erase(hair.w.begin() + static_cast<std::ptrdiff_t>(c)); }
        }
        clothes = palette(pixels_where([&](u32 j) {
            const Vec2 q = uv[j];
            return q.y > 1.45f && q.y < 3.2f && std::fabs(q.x) < 1.3f + 0.5f * (q.y - 1.45f) && background(j) < 0.35f && skin.distance(sp.color[j]) > 5.5f && seen_as(j, {kAnimeHair, kAnimeFace, kAnimeNeck}) < 0.6f
                && (hair.empty() || hair.distance(sp.color[j]) > 14.0f || std::fabs(q.x) < 0.45f);
        }), 7, 0.03f);
        if (!out.cutout) back = palette(pixels_where([&](u32 j) { return net[j][kPersonBackground] > 0.85f; }), 6, 0.04f);
    }
    // A mecha clara ao lado do pescoço não ensina cor de pele.
    for (usize c = skin.c.size(); out.drawing && c-- > 1;)
        if (!hair.empty() && hair.distance(skin.c[c]) < 6.0f && dist(skin.c[c], skin.c[0]) > 8.0f) {
            skin.c.erase(skin.c.begin() + static_cast<std::ptrdiff_t>(c));
            skin.w.erase(skin.w.begin() + static_cast<std::ptrdiff_t>(c));
        }
    report(0.3f);

    // --- 1) Que matéria é cada pedaço: fundo, cabelo, pele, roupa, acessório. ---
    enum Kind : u8 { kBack = 0, kHair, kSkin, kClothes, kThing, kKinds };
    // O que a rede de desenhos diz de um pedaço, nas cinco matérias. Braço e perna podem
    // ser pele nua ou pano: quem escolhe entre os dois é a cor (dá no mesmo papel, corpo).
    const auto taught_kinds = [&](u32 j) {
        const auto& a = seen14[j];
        const f32 limb = a[kAnimeArms] + a[kAnimeLegs];
        std::array<f32, kKinds> r{};
        r[kBack] = a[kAnimeBackground];
        r[kHair] = a[kAnimeHair];
        r[kSkin] = a[kAnimeFace] + a[kAnimeEyes] + a[kAnimeGlasses] + a[kAnimeEars] + a[kAnimeMouth] + a[kAnimeNeck] + a[kAnimeNose] + limb;
        r[kClothes] = a[kAnimeClothes] + limb + (uv[j].y > 0.9f ? a[kAnimeObject] : 0.0f);
        r[kThing] = a[kAnimeHeadwear] + (uv[j].y > 0.9f ? 0.0f : a[kAnimeObject]);
        return r;
    };
    std::vector<f32> cost(static_cast<usize>(N) * kKinds);
    for (u32 j = 0; j < N; ++j) {
        f32* c = &cost[static_cast<usize>(j) * kKinds];
        if (!spVis[j]) { c[kBack] = 0.0f; for (u32 k = 1; k < kKinds; ++k) c[k] = 1e4f; continue; }
        const Vec2 q = uv[j];
        const f32 in = ovalD[j], ink = 1.0f - 0.85f * sp.line[j], r = std::hypot(q.x, q.y);
        // Desenho: distância de cor. O traço não vota.
        const auto term = [&](const Palette& p, f32 scale) { return p.empty() ? 2.2f : std::min(p.distance(sp.color[j]) / scale, 4.0f) * ink; };
        // Abaixo do queixo a gola branca fica perto da pele: ali a pele é mais exigente.
        f32 d[kKinds] = {0.0f, term(hair, 9.0f), term(skin, 9.0f - 3.5f * sstep(0.95f, 1.15f, q.y)), term(clothes, 9.0f), 1.35f * ink + 0.5f};
        // Longe das cores do cabelo e abaixo do queixo: é roupa que a paleta não conhece.
        if (out.drawing && !hair.empty()) d[kHair] += 2.0f * sstep(14.0f, 24.0f, hair.distance(sp.color[j])) * sstep(0.95f, 1.2f, q.y) * ink;
        // Lugar: o cabelo não cobre bochecha e queixo; a roupa não sobe no rosto; a pele fica no rosto e no pescoço.
        d[kHair] += 1.6f * sstep(0.02f, -0.18f, in) * sstep(-0.25f, 0.25f, q.y) + 1.1f * sstep(1.9f, 3.2f, q.y) * sstep(1.8f, 1.0f, std::fabs(q.x));
        // Olho é do rosto: nem cílio preto vira cabelo. Entre as clavículas não passa cabelo.
        if (out.drawing) { const f32 z = sstep(1.1f, 0.85f, eye_zone(sp.center[j].x, sp.center[j].y, sp.color[j].l < 35.0f || sp.line[j] > 0.5f ? 1.25f : 1.0f)); d[kHair] += 4.0f * z; d[kThing] += 4.0f * z; d[kSkin] -= 1.0f * z; }
        d[kHair] += 1.6f * sstep(1.12f, 1.3f, q.y) * sstep(0.65f, 0.35f, std::fabs(q.x));
        d[kSkin] += 2.2f * sstep(0.10f, 0.45f, in) * sstep(1.05f, 0.75f, q.y) * (1.0f - 0.8f * sstep(-0.7f, -0.95f, q.y) * sstep(1.0f, 0.7f, std::fabs(q.x)))
                  + 3.0f * sstep(-1.12f, -1.3f, q.y);
        d[kSkin] -= 0.8f * sstep(-0.02f, -0.15f, in) * sstep(-0.35f, 0.1f, q.y);
        d[kClothes] += 5.0f * sstep(1.15f, 0.85f, q.y) * sstep(2.6f, 1.9f, r);
        d[kThing] += 5.0f * sstep(0.04f, -0.04f, in) + 2.5f * sstep(0.95f, 1.15f, q.y);
        // Foto: as classes da rede mandam.
        const auto logp = [](f32 p) { return -std::log(std::max(p, 0.004f)) * 1.3f; };
        const auto& m = net[j];
        const f32 f[kKinds] = {0.0f, logp(m[kPersonHair]), logp(m[kPersonFace] + m[kPersonBody]), logp(m[kPersonClothes] + (q.y > 0.9f ? m[kPersonOther] : 0.0f)),
                               logp(q.y > 0.9f ? 0.0f : m[kPersonOther]) + 0.4f};
        for (u32 k = 1; k < kKinds; ++k) c[k] = d[k] * (1.0f - photo) + f[k] * photo;
        if (taught) {
            // A rede manda; a cor e o lugar desempatam a borda, que nela é grossa.
            // Quanto menos certa ela está, mais valem a cor e o lugar; e pele lisa no meio do
            // rosto não vira cabelo.
            auto r = taught_kinds(j);
            if (in < -0.08f && skin.distance(sp.color[j]) < 5.0f && (hair.empty() || hair.distance(sp.color[j]) > 14.0f)) r[kHair] *= 0.05f;
            // Se é fundo ou personagem decide-se abaixo, uma vez só: aqui conta que parte
            // seria. Sem isso, um "fundo" errado da rede encarecia todas as partes e furava a
            // mão ou a roupa. Onde ela não vê parte nenhuma, valem a cor e o lugar.
            const f32 body = r[kHair] + r[kSkin] + r[kClothes] + r[kThing];
            for (u32 k = 1; k < kKinds; ++k) r[k] = (r[k] + 0.01f) / (std::min(body, 1.0f) + 0.04f);
            const f32 firm = sstep(0.45f, 0.85f, *std::max_element(r.begin() + 1, r.end())) * sstep(0.1f, 0.5f, body);
            for (u32 k = 1; k < kKinds; ++k) c[k] = (0.9f - 0.55f * firm) * d[k] - (0.7f + 0.9f * firm) * std::log(std::max(r[k], 0.01f)) * (0.4f + 0.6f * ink);
        }
        // Fundo: a transparência da imagem, ou o recorte da rede + a cor do fundo.
        if (out.cutout) { c[kBack] = 1e4f; continue; }
        // Num desenho é fundo o que as duas redes dizem que é; se a de pessoas vê corpo, a cor desempata.
        const f32 p = clampf(taught ? seen14[j][kAnimeBackground] * (0.15f + 0.85f * sstep(0.1f, 0.6f, m[kPersonBackground])) : m[kPersonBackground], 0.004f, 0.996f);
        f32 b = -std::log(p) * 1.4f;
        const f32 s = -std::log(1.0f - p) * 1.4f;
        if (out.drawing && !back.empty()) b += clampf((back.distance(sp.color[j]) - 8.0f) / 14.0f, 0.0f, 1.2f) * ink;
        if (in < -0.02f) b += 6.0f;
        c[kBack] = b + std::min(std::min({c[kHair], c[kSkin], c[kClothes], c[kThing]}), 1.5f) * 0.5f;
        for (u32 k = 1; k < kKinds; ++k) c[k] += s;
    }
    const auto smooth = [&](f32 strength, f32 sigma, const auto& keep) {
        std::vector<Link> l;
        for (const Link& k : sp.links) {
            if (!keep(k.a) || !keep(k.b)) continue;
            const f32 e = dist(sp.color[k.a], sp.color[k.b]), ink = std::max(sp.line[k.a], sp.line[k.b]);
            // Duas tintas iguais: caro separar. Traço no meio: barato.
            l.push_back({k.a, k.b, strength * (k.w / cell) * std::exp(-e * e / (2.0f * sigma * sigma)) * (1.0f - 0.6f * ink) + 0.04f});
        }
        return l;
    };
    const auto argmin = [](const std::vector<f32>& c, u32 K) {
        std::vector<u8> l(c.size() / K);
        for (usize j = 0; j < l.size(); ++j) {
            const f32* v = &c[j * K];
            l[j] = static_cast<u8>(std::min_element(v, v + K) - v);
        }
        return l;
    };
    std::vector<u8> kind = argmin(cost, kKinds);
    // A tinta do contorno não é matéria nenhuma: fica com a do vizinho sem tinta.
    const auto ink_follows = [&] {
        if (!out.drawing) return;
        std::vector<u8> ink(N, 0);
        for (u32 j = 0; j < N; ++j)
            ink[j] = spVis[j] && ((sp.line[j] > 0.55f && sp.color[j].l < 32.0f) || (kind[j] == kThing && sp.color[j].l < 24.0f && hair.distance(sp.color[j]) > 20.0f && background(j) < 0.9f));
        for (u32 round = 0; round < 6; ++round) {
            std::vector<std::array<f32, kKinds>> vote(N, std::array<f32, kKinds>{});
            bool any = false;
            for (const Link& k : sp.links)
                for (const auto& [a, b] : {std::pair{k.a, k.b}, std::pair{k.b, k.a}})
                    if (ink[a] && !ink[b] && spVis[b]) { vote[a][kind[b]] += k.w; any = true; }
            if (!any) break;
            for (u32 j = 0; j < N; ++j) {
                if (!ink[j]) continue;
                vote[j][kBack] *= 0.02f;   // o contorno é do personagem, não do fundo
                f32 sum = 0.0f;
                for (f32 v : vote[j]) sum += v;
                if (sum <= 0.0f) continue;
                kind[j] = static_cast<u8>(std::max_element(vote[j].begin(), vote[j].end()) - vote[j].begin());
                ink[j] = 0;
            }
        }
    };
    expand(cost, kKinds, smooth(1.5f, 9.0f, [&](u32 j) { return spVis[j] != 0; }), kind);
    // Cabelo com a ponta ou o avesso de outra cor: o que emoldura o rosto colado no
    // cabelo e não existe na roupa é cabelo também, até a ponta.
    if (out.drawing && !hair.empty()) {
        const std::vector<Lab> frame = pixels_where([&](u32 j) {
            const Vec2 q = uv[j];
            return ovalD[j] > 0.05f && q.y > 0.0f && q.y < 1.15f && std::fabs(q.x) > 0.75f && std::fabs(q.x) < 1.9f && background(j) < 0.3f && sp.color[j].l > 24.0f
                && hair.distance(sp.color[j]) > 12.0f && skin.distance(sp.color[j]) > 14.0f && (clothes.empty() || clothes.distance(sp.color[j]) > 12.0f);
        });
        if (static_cast<f32>(frame.size()) > 0.03f * halfW * halfW) {
            const Palette more = palette(frame, 2, 0.3f);
            std::vector<f32> touch(more.c.size(), 0.0f), rim(more.c.size(), 0.0f);
            const auto shade_of = [&](u32 j) {
                if (!spVis[j] || sp.line[j] > 0.45f) return -1;
                i32 b = -1;
                for (usize c = 0; c < more.c.size(); ++c) if (dist(sp.color[j], more.c[c]) < 9.0f && (b < 0 || dist(sp.color[j], more.c[c]) < dist(sp.color[j], more.c[static_cast<usize>(b)]))) b = static_cast<i32>(c);
                return b;
            };
            // Vizinhança por cima do traço: quem está a até um traço de distância.
            for (u32 j = 0; j < N; ++j) {
                const i32 c = shade_of(j);
                if (c < 0 || uv[j].y > 1.3f) continue;
                for (u32 q = 0; q < N; ++q) {
                    if (!spVis[q] || sp.line[q] > 0.45f || shade_of(q) >= 0) continue;
                    const Vec2 d = sp.center[q] - sp.center[j];
                    if (std::fabs(d.x) > 3.0f * cell || std::fabs(d.y) > 3.0f * cell) continue;
                    rim[static_cast<usize>(c)] += 1.0f;
                    touch[static_cast<usize>(c)] += kind[q] == kHair ? 1.0f : 0.0f;
                }
            }
            bool added = false;
            std::vector<std::vector<u32>> around(N);
            for (const Link& k : sp.links) { around[k.a].push_back(k.b); around[k.b].push_back(k.a); }
            for (usize c = 0; c < more.c.size(); ++c) {
                if (std::getenv("AUREA_TRACE")) std::fprintf(stderr, "ponta: %.0f %.0f %.0f peso %.2f cabelo %.2f\n", static_cast<f64>(more.c[c].l), static_cast<f64>(more.c[c].a), static_cast<f64>(more.c[c].b), static_cast<f64>(more.w[c]), static_cast<f64>(touch[c] / std::max(rim[c], 1.0f)));
                if (touch[c] < 0.2f * rim[c]) continue;
                // 20/12/2026 (Discord 1.2.4, item 8): a cor vale por PEDAÇO, não na
                // imagem toda. Pedaço = a mancha dessa cor (o traço do contorno não
                // corta a mecha). Só é cabelo o pedaço que fica ao lado da cabeça:
                // a espada nas costas, da mesma cor de um reflexo da mecha, saía como
                // cabelo e balançava com ele.
                const auto mine = [&](u32 j) { return shade_of(j) == static_cast<i32>(c) && uv[j].y <= 2.2f; };
                std::vector<u8> seen(N, 0);
                std::vector<u32> piece;
                for (u32 s0 = 0; s0 < N; ++s0) {
                    if (seen[s0] || !mine(s0)) continue;
                    piece.assign(1, s0);
                    seen[s0] = 1;
                    f32 area = 0.0f, across = 0.0f;
                    for (usize k = 0; k < piece.size(); ++k) {
                        const u32 j = piece[k];
                        area += sp.area[j];
                        across += sp.area[j] * uv[j].x;
                        for (u32 a : around[j]) {
                            if (!seen[a] && mine(a)) { seen[a] = 1; piece.push_back(a); continue; }
                            if (sp.line[a] <= 0.45f) continue;
                            for (u32 b : around[a]) if (!seen[b] && mine(b)) { seen[b] = 1; piece.push_back(b); }
                        }
                    }
                    // O mesmo limite da moldura acima (|x| < 1,9 rosto).
                    if (!(std::fabs(across / std::max(area, 1.0f)) < 1.9f)) continue;
                    for (u32 j : piece) {
                        f32* v = &cost[static_cast<usize>(j) * kKinds];
                        v[kHair] = std::min(v[kHair], 0.15f);
                    }
                    added = true;
                }
            }
            // A cor nova passa a ser do cabelo: o laço não cresce por cima dela.
            for (usize c = 0; c < more.c.size(); ++c) if (touch[c] >= 0.2f * rim[c]) { hair.c.push_back(more.c[c]); hair.w.push_back(0.1f); }
            if (added) expand(cost, kKinds, smooth(1.5f, 9.0f, [&](u32 j) { return spVis[j] != 0; }), kind);
        }
    }
    ink_follows();
    report(0.45f);

    // Pedaços que não fazem sentido sozinhos: brilho dentro do cabelo é cabelo;
    // acessório de verdade tem tamanho e cor própria.
    const auto tidy = [&] {
        std::vector<std::vector<u32>> near(N);
        for (const Link& k : sp.links) { near[k.a].push_back(k.b); near[k.b].push_back(k.a); }
        std::vector<u8> seen(N, 0);
        std::vector<u32> piece;
        for (u32 s0 = 0; s0 < N; ++s0) {
            if (seen[s0] || !spVis[s0]) continue;
            const u8 k = kind[s0];
            piece.assign(1, s0);
            seen[s0] = 1;
            f32 area = 0.0f, l = 0.0f, chroma = 0.0f, v = 0.0f, zone = 0.0f, edge[kKinds] = {};
            Lab c;
            for (usize at = 0; at < piece.size(); ++at) {
                const u32 j = piece[at];
                const f32 a = sp.area[j];
                area += a;
                l += a * sp.color[j].l;
                c.l += a * sp.color[j].l; c.a += a * sp.color[j].a; c.b += a * sp.color[j].b;
                chroma += a * std::hypot(sp.color[j].a, sp.color[j].b);
                v += a * uv[j].y;
                zone += a * eye_zone(sp.center[j].x, sp.center[j].y);
                for (u32 q : near[j]) {
                    if (kind[q] != k) edge[kind[q]] += 1.0f;
                    else if (!seen[q]) { seen[q] = 1; piece.push_back(q); }
                }
            }
            l /= area; chroma /= area; v /= area; zone /= area;
            c = Lab{c.l / area, c.a / area, c.b / area};
            const u8 most = static_cast<u8>(std::max_element(edge, edge + kKinds) - edge);
            const f32 total = std::max(edge[0] + edge[1] + edge[2] + edge[3] + edge[4], 1.0f), rel = area / (halfW * halfW);
            u8 to = k;
            if (k == kThing && edge[kSkin] > 0.1f * total && skin.distance(c) < 17.0f) to = kSkin;
            else if (k == kThing && (rel < 0.012f || (chroma < 16.0f && l > 55.0f && edge[kHair] > 0.6f * total))) to = most;
            // Brilho colorido cercado de cabelo.
            else if (out.drawing && k == kThing && rel < 0.8f && v < 0.3f && edge[kHair] > 0.72f * total) to = kHair;
            if (k == kClothes && v < 0.8f && rel < 1.5f) to = most;
            if (k == kHair && rel < 0.01f) to = most;
            // Sombra do queixo sobre o pescoço: presa entre o rosto e a pele de baixo.
            if (out.drawing && k == kHair && rel < 0.35f && v > 0.9f && v < 1.6f && edge[kSkin] > 0.5f * total) to = kSkin;
            // Cílio solto do cabelo: é do olho.
            if (out.drawing && k == kHair && rel < 0.16f && zone < 1.45f && edge[kSkin] > 0.0f) to = kSkin;
            if (k == kSkin && rel < 0.02f && v < 0.9f && ovalD[s0] > 0.02f) to = most;
            if (to != k && edge[to] > 0.0f) for (u32 j : piece) kind[j] = to;
        }
    };
    tidy();
    // O laço cresce pelo que não tem cor de cabelo e está colado nele (fitas, pingentes).
    if (!hair.empty()) {
        for (u32 round = 0; round < 10; ++round) {
            std::vector<u32> add;
            for (const Link& k : sp.links)
                for (const auto& [a, b] : {std::pair{k.a, k.b}, std::pair{k.b, k.a}})
                    if (kind[a] == kThing && (kind[b] == kHair || kind[b] == kBack) && ovalD[b] > 0.0f && uv[b].y < 0.95f
                        && hair.distance(sp.color[b]) > 13.0f && background(b) < 0.5f && !(out.drawing && sp.line[b] > 0.55f && sp.color[b].l < 32.0f)
                        && !(sp.color[b].l > 72.0f && std::hypot(sp.color[b].a, sp.color[b].b) < 15.0f)) add.push_back(b);
            if (add.empty()) break;
            for (u32 j : add) kind[j] = kThing;
        }
    }
    tidy();
    if (out.drawing) {
        // Cabelo de duas cores: o que passa para o cabelo num degradê, sem contorno
        // no meio, é a mesma mecha. O laço tem cor própria e borda viva.
        {
            std::vector<u32> grow;
            std::vector<u8> was = kind;
            for (u32 round = 0; round < 400; ++round) {
                grow.clear();
                for (const Link& k : sp.links)
                    for (const auto& [a, b] : {std::pair{k.a, k.b}, std::pair{k.b, k.a}})
                        if (kind[a] == kHair && kind[b] == kThing && sp.line[a] < 0.35f && sp.line[b] < 0.35f && dist(sp.color[a], sp.color[b]) < 7.0f) grow.push_back(b);
                if (grow.empty()) break;
                for (u32 j : grow) kind[j] = kHair;
            }
            // Só vale se a peça quase toda passou: um pingo do laço não vira cabelo.
            std::vector<std::vector<u32>> near(N);
            for (const Link& k : sp.links) { near[k.a].push_back(k.b); near[k.b].push_back(k.a); }
            std::vector<u8> seen(N, 0);
            for (u32 s0 = 0; s0 < N; ++s0) {
                if (seen[s0] || !spVis[s0] || was[s0] != kThing) continue;
                std::vector<u32> piece(1, s0);
                seen[s0] = 1;
                f32 all = 0.0f, passed = 0.0f;
                for (usize k = 0; k < piece.size(); ++k) {
                    const u32 j = piece[k];
                    all += sp.area[j];
                    if (kind[j] == kHair) passed += sp.area[j];
                    for (u32 q : near[j]) if (!seen[q] && spVis[q] && was[q] == kThing) { seen[q] = 1; piece.push_back(q); }
                }
                const u8 to = passed > 0.55f * all ? kHair : kThing;
                for (u32 j : piece) kind[j] = to;
            }
        }
        // Cabelo nasce na cabeça: o escuro que não chega até ela é roupa ou objeto.
        std::vector<std::vector<u32>> near(N);
        for (const Link& k : sp.links) { near[k.a].push_back(k.b); near[k.b].push_back(k.a); }
        std::vector<u8> held(N, 0);
        std::vector<u32> queue;
        for (u32 j = 0; j < N; ++j)
            if (spVis[j] && kind[j] == kHair && uv[j].y < 0.55f && std::hypot(uv[j].x, uv[j].y) < 1.7f) { held[j] = 1; queue.push_back(j); }
        // Abaixo do queixo o caminho é pela mecha, não pelo traço do contorno da roupa.
        for (usize k = 0; k < queue.size(); ++k)
            for (u32 q : near[queue[k]])
                if (!held[q] && spVis[q] && !(uv[q].y > 1.3f && sp.line[q] > 0.6f) && (kind[q] == kHair || (kind[q] == kThing && uv[q].y < 1.0f))) { held[q] = 1; queue.push_back(q); }
        for (u32 j = 0; j < N; ++j) if (spVis[j] && kind[j] == kHair && !held[j]) kind[j] = uv[j].y > 0.6f ? kClothes : kThing;
        // O que cobre a testa é franja, seja de que cor for; o que está longe da
        // cabeça não é acessório dela.
        std::vector<u8> seen(N, 0);
        for (u32 s0 = 0; s0 < N; ++s0) {
            if (seen[s0] || !spVis[s0] || kind[s0] != kThing) continue;
            std::vector<u32> piece(1, s0);
            seen[s0] = 1;
            f32 area = 0.0f, brow = 0.0f, rim = 0.0f, rimHair = 0.0f, rimSkin = 0.0f;
            Vec2 c{};
            for (usize k = 0; k < piece.size(); ++k) {
                const u32 j = piece[k];
                area += sp.area[j];
                if (ovalD[j] < -0.04f && uv[j].y < 0.1f) brow += sp.area[j];
                c = c + uv[j] * sp.area[j];
                for (u32 q : near[j]) {
                    if (spVis[q] && kind[q] != kThing) { rim += 1.0f; rimHair += kind[q] == kHair ? 1.0f : 0.0f; rimSkin += kind[q] == kSkin ? 1.0f : 0.0f; }
                    if (!seen[q] && spVis[q] && kind[q] == kThing) { seen[q] = 1; piece.push_back(q); }
                }
            }
            c = c * (1.0f / std::max(area, 1.0f));
            // O vão escuro entre as mechas e o pescoço é o cabelo de trás, na sombra.
            const bool inner = c.y > 0.35f && c.y < 1.6f && std::fabs(c.x) < 1.5f && area > 0.08f * halfW * halfW && rimHair > 0.3f * rim;
            // A sombra chapada embaixo do queixo é do pescoço: fica quando a cabeça vira.
            const bool shade = c.y > 0.95f && c.y < 1.5f && std::fabs(c.x) < 0.45f && rimSkin > 0.6f * rim;
            if (shade) for (u32 j : piece) kind[j] = kSkin;
            else if (inner || brow > 0.03f * halfW * halfW) for (u32 j : piece) kind[j] = kHair;
            else if (std::fabs(c.x) > 2.0f && c.y > -1.4f) for (u32 j : piece) kind[j] = kClothes;
        }
    }

    // As regras acima foram feitas para quando só havia cor. Onde a rede tem certeza,
    // nenhuma delas desfaz o que ela viu.
    if (taught)
        for (u32 j = 0; j < N; ++j) {
            if (!spVis[j]) continue;
            const auto r = taught_kinds(j);
            const usize best = static_cast<usize>(std::max_element(r.begin() + (out.cutout ? 1 : 0), r.end()) - r.begin());
            if (r[best] > 0.80f && r[kind[j]] < 0.25f) kind[j] = static_cast<u8>(best);
        }
    ink_follows();
    if (out.drawing && !out.cutout) {
        // Luz de recorte na beirada do cabelo, da cor do fundo: está do lado de dentro
        // do contorno e encosta no cabelo sem traço no meio. O vão de verdade (entre o
        // braço e o corpo) tem traço em volta inteira.
        std::vector<std::vector<u32>> near(N);
        for (const Link& k : sp.links) { near[k.a].push_back(k.b); near[k.b].push_back(k.a); }
        const auto open = [&](u32 j) { return spVis[j] && kind[j] == kBack && sp.line[j] < 0.5f; };
        std::vector<u8> seen(N, 0);
        for (u32 s0 = 0; s0 < N; ++s0) {
            if (seen[s0] || !open(s0)) continue;
            std::vector<u32> piece(1, s0);
            seen[s0] = 1;
            f32 area = 0.0f, rim = 0.0f, soft[kKinds] = {};
            for (usize k = 0; k < piece.size(); ++k) {
                const u32 j = piece[k];
                area += sp.area[j];
                for (u32 q : near[j]) {
                    if (kind[q] != kBack || sp.line[q] >= 0.5f) rim += 1.0f;
                    if (kind[q] != kBack && sp.line[q] < 0.5f) soft[kind[q]] += 1.0f;
                    if (!seen[q] && open(q)) { seen[q] = 1; piece.push_back(q); }
                }
            }
            if (area > 0.5f * halfW * halfW || soft[kHair] < 0.25f * rim) continue;
            for (u32 j : piece) kind[j] = kHair;
        }
        ink_follows();
    }

    // --- 2) Dentro de cada matéria: rosto/orelha/pescoço/corpo e cabelo da frente/de trás. ---
    std::vector<i32> bodyLo(h, W), bodyHi(h, -1);
    for (usize i = 0; i < n; ++i) {
        if (!vis[i] || kind[sp.id[i]] != kClothes || uv[sp.id[i]].y < 1.0f) continue;
        const i32 x = static_cast<i32>(i % w);
        const usize y = i / w;
        bodyLo[y] = std::min(bodyLo[y], x);
        bodyHi[y] = std::max(bodyHi[y], x);
    }
    std::vector<u8> role(N, kNone);
    std::vector<f32> lock(N, 0.0f);
    {
        enum { kF = 0, kE, kK, kB, kS };
        // O pescoço desce do queixo entre o eixo da cabeça e a vertical (cabeça inclinada).
        const f32 nl = std::max(std::hypot(dv.x, dv.y + 1.0f), 0.2f);
        const Vec2 nd{dv.x / nl, (dv.y + 1.0f) / nl}, nr{nd.y, -nd.x};
        const auto neck_at = [&](u32 j) {
            const Vec2 d = sp.center[j] - chin;
            return Vec2{std::fabs(d.x * nr.x + d.y * nr.y) / halfW, 1.0f + (d.x * nd.x + d.y * nd.y) / halfH};
        };
        std::vector<f32> c(static_cast<usize>(N) * kS, 0.0f);
        for (u32 j = 0; j < N; ++j) {
            if (kind[j] != kSkin) continue;
            f32* q = &c[static_cast<usize>(j) * kS];
            const Vec2 p = uv[j];
            const f32 in = ovalD[j], side = std::fabs(p.x);
            if (!out.drawing) {
                q[kF] = 3.0f * sstep(-0.04f, 0.16f, in);
                q[kE] = 0.5f + 4.0f * sstep(0.02f, -0.12f, in) + 5.0f * sstep(0.85f, 0.35f, side) + 5.0f * sstep(0.75f, 1.0f, p.y) + 4.0f * sstep(-0.35f, -0.7f, p.y);
                q[kK] = 4.0f * sstep(0.04f, -0.08f, in) + 5.0f * sstep(0.85f, 0.6f, p.y) + 4.0f * sstep(0.9f, 1.25f, side) + 3.0f * sstep(1.75f, 2.3f, p.y);
                q[kB] = 1.0f + 5.0f * sstep(1.5f, 1.1f, p.y) * sstep(1.6f, 1.2f, side) + 4.0f * sstep(0.05f, -0.05f, in);
                continue;
            }
            // Mão, braço e ombro têm a cor do rosto: o que decide é o lugar. Orelha só
            // do lado da cabeça, pescoço só na coluna dele; o resto da pele é corpo.
            const Vec2 k = neck_at(j);
            const f32 earSpot = sstep(1.45f, 1.2f, side) * sstep(0.7f, 1.0f, side) * sstep(0.8f, 0.55f, p.y) * sstep(-0.7f, -0.4f, p.y);
            q[kF] = 3.0f * sstep(-0.04f, 0.16f, in) + 4.0f * sstep(0.18f, 0.4f, in);
            q[kE] = 0.5f + 4.0f * sstep(0.02f, -0.12f, in) + 6.0f * (1.0f - earSpot);
            q[kK] = 4.0f * sstep(0.04f, -0.08f, in) + 5.0f * sstep(0.9f, 0.7f, k.y) + 5.0f * sstep(0.75f, 1.05f, k.x) + 5.0f * sstep(1.7f, 2.2f, k.y);
            q[kB] = 1.0f + 4.0f * sstep(1.6f, 1.25f, k.y) * sstep(0.85f, 0.6f, k.x) * sstep(0.7f, 0.9f, k.y) + 4.0f * sstep(0.05f, -0.05f, in) + 3.0f * earSpot
                  + 4.0f * sstep(0.1f, -0.15f, p.y) * sstep(0.35f, 0.2f, in);   // a testa acima da linha é do rosto
            if (taught) {
                const auto& a = seen14[j];
                const f32 r[kS] = {a[kAnimeFace] + a[kAnimeEyes] + a[kAnimeGlasses] + a[kAnimeMouth] + a[kAnimeNose], a[kAnimeEars], a[kAnimeNeck], a[kAnimeClothes] + a[kAnimeArms] + a[kAnimeLegs] + a[kAnimeObject]};
                const f32 all = std::max(r[0] + r[1] + r[2] + r[3], 0.05f);
                for (u32 m = 0; m < kS; ++m) q[m] = 0.35f * q[m] - 1.6f * std::log(std::max(r[m] / all, 0.01f));
            }
        }
        std::vector<u8> l = argmin(c, kS);
        const auto is = [&](u32 j) { return spVis[j] && kind[j] == kSkin; };
        expand(c, kS, smooth(1.2f, 7.0f, is), l);
        if (out.drawing) {
            // Pescoço que não encosta no queixo é ombro ou mão; "rosto" solto também.
            std::vector<std::vector<u32>> near(N);
            for (const Link& k : sp.links) { near[k.a].push_back(k.b); near[k.b].push_back(k.a); }
            for (const u8 what : {static_cast<u8>(kF), static_cast<u8>(kK)}) {
                std::vector<u8> held(N, 0);
                std::vector<u32> queue;
                for (u32 j = 0; j < N; ++j) {
                    if (!is(j) || l[j] != what) continue;
                    const Vec2 k = neck_at(j);
                    if (what == kF ? ovalD[j] < 0.0f : k.x < 0.75f && k.y < 1.45f) { held[j] = 1; queue.push_back(j); }
                }
                for (usize k = 0; k < queue.size(); ++k) for (u32 q : near[queue[k]]) if (!held[q] && is(q) && l[q] == what) { held[q] = 1; queue.push_back(q); }
                for (u32 j = 0; j < N; ++j) if (is(j) && l[j] == what && !held[j] && !(what == kF && uv[j].y < 0.4f && std::fabs(uv[j].x) < 1.1f)) l[j] = kB;
            }
        }
        const u8 roles[kS] = {kPartFace, kPartEars, kPartNeck, kPartBody};
        for (u32 j = 0; j < N; ++j) if (is(j)) role[j] = roles[l[j]];
    }
    {
        enum { kFront = 0, kBehind, kS };
        const auto over_body = [&](f32 x, f32 y) {
            const usize k = static_cast<usize>(std::clamp(static_cast<i32>(y), 0, H - 1));
            const f32 gap = 0.04f * halfW;
            return face_uv(x, y).y > 1.0f && bodyHi[k] > bodyLo[k] && x > static_cast<f32>(bodyLo[k]) + gap && x < static_cast<f32>(bodyHi[k]) - gap;
        };
        // A mecha que cai na frente da roupa é uma só até a raiz: sobe pela coluna.
        for (u32 x = 0; x < w; ++x) {
            bool on = false;
            for (u32 y = h; y-- > 0;) {
                const usize i = static_cast<usize>(y) * w + x;
                if (!vis[i] || kind[sp.id[i]] != kHair) { on = false; continue; }
                on = on || over_body(static_cast<f32>(x) + 0.5f, static_cast<f32>(y) + 0.5f);
                if (on) lock[sp.id[i]] += 1.0f / std::max(sp.area[sp.id[i]], 1.0f);
            }
        }
        // A luz comum do cabelo: o miolo de trás está na sombra dela.
        f32 lit = 0.0f;
        if (taught) {
            std::vector<f32> v;
            for (u32 j = 0; j < N; ++j) if (kind[j] == kHair && sp.line[j] < 0.45f) v.push_back(sp.color[j].l);
            if (!v.empty()) { std::nth_element(v.begin(), v.begin() + static_cast<std::ptrdiff_t>(v.size() / 2), v.end()); lit = v[v.size() / 2]; }
        }
        std::vector<f32> c(static_cast<usize>(N) * kS, 0.0f);
        for (u32 j = 0; j < N; ++j) {
            if (kind[j] != kHair) continue;
            f32* q = &c[static_cast<usize>(j) * kS];
            const Vec2 p = uv[j];
            const f32 side = std::fabs(p.x), in = ovalD[j], down = std::min(lock[j], 1.0f);
            // Em cima do rosto, a coroa e o que cai na frente da roupa = frente; o vão
            // entre o maxilar e o ombro e o que passa por fora da roupa = atrás.
            q[kBehind] = 3.0f * sstep(0.10f, -0.04f, in) * (in > 0.0f ? sstep(0.6f, 0.4f, p.y) : 1.0f) + 1.6f * sstep(1.25f, 0.95f, side) * sstep(0.2f, -0.4f, p.y) + 2.4f * down;
            q[kFront] = (1.4f * sstep(1.15f, 1.6f, side) + 0.5f * sstep(0.1f, 0.5f, in) * sstep(-0.2f, 0.4f, p.y)) * (1.0f - down)
                      + (p.y > 1.0f ? 1.6f * (1.0f - down) : 0.0f) + 3.0f * sstep(0.02f, 0.08f, in) * sstep(0.3f, 0.5f, p.y) * sstep(1.12f, 0.95f, side);
            if (!taught) continue;
            // Com o cabelo inteiro bem marcado, o lugar só dá as certezas: em cima do rosto e
            // a coroa = frente; bem para fora e o vão entre o maxilar e o ombro = atrás. No
            // meio ninguém manda, e o corte acha o caminho pelo traço que separa as mechas.
            q[kBehind] = 3.0f * sstep(0.06f, -0.04f, in) + 2.0f * sstep(1.05f, 0.8f, side) * sstep(0.0f, -0.35f, p.y);
            q[kFront] = 1.5f * sstep(1.7f, 2.3f, side) + 0.8f * sstep(1.1f, 1.6f, p.y)
                      + (0.7f + 1.9f * sstep(3.0f, 12.0f, lit - sp.color[j].l)) * sstep(0.03f, 0.10f, in) * sstep(0.45f, 0.65f, p.y) * sstep(1.0f, 0.8f, side);
        }
        std::vector<u8> l = argmin(c, kS);
        const auto is = [&](u32 j) { return spVis[j] && kind[j] == kHair; };
        if (taught) {
            std::vector<Link> l2;
            for (const Link& k : sp.links) {
                if (!is(k.a) || !is(k.b)) continue;
                const f32 e = dist(sp.color[k.a], sp.color[k.b]), ink = std::max(sp.line[k.a], sp.line[k.b]);
                l2.push_back({k.a, k.b, 3.2f * (k.w / cell) * std::exp(-e * e / 200.0f) * (1.0f - 0.92f * ink) + 0.03f});
            }
            expand(c, kS, l2, l);
        } else expand(c, kS, smooth(1.4f, 8.0f, is), l);
        if (out.drawing) {
            // Chifre, orelha de bicho, laço no alto da cabeça: cor bem diferente da do
            // cabelo. É uma peça só; partida em frente e atrás ela racha quando a cabeça vira.
            Lab main{};
            f32 mass = 0.0f;
            {
                std::vector<f32> ls;
                for (u32 j = 0; j < N; ++j) if (is(j) && sp.line[j] < 0.45f) ls.push_back(sp.color[j].l);
                f32 mid = 50.0f;
                if (!ls.empty()) { std::nth_element(ls.begin(), ls.begin() + static_cast<std::ptrdiff_t>(ls.size() / 2), ls.end()); mid = ls[ls.size() / 2]; }
                for (u32 j = 0; j < N; ++j) {
                    if (!is(j) || sp.line[j] >= 0.45f || std::fabs(sp.color[j].l - mid) > 12.0f) continue;
                    main.l += sp.color[j].l * sp.area[j];
                    main.a += sp.color[j].a * sp.area[j];
                    main.b += sp.color[j].b * sp.area[j];
                    mass += sp.area[j];
                }
            }
            if (mass > 0.0f) {
                main = Lab{main.l / mass, main.a / mass, main.b / mass};
                const auto odd = [&](u32 j) { return is(j) && sp.line[j] < 0.6f && sp.color[j].l > 18.0f && dist(sp.color[j], main) > 32.0f && uv[j].y < 0.35f; };
                std::vector<std::vector<u32>> near(N);
                for (const Link& k : sp.links) { near[k.a].push_back(k.b); near[k.b].push_back(k.a); }
                std::vector<u8> seen(N, 0);
                for (u32 s = 0; s < N; ++s) {
                    if (seen[s] || !odd(s)) continue;
                    std::vector<u32> part{s};
                    seen[s] = 1;
                    for (usize k = 0; k < part.size(); ++k) for (u32 q : near[part[k]]) if (!seen[q] && odd(q)) { seen[q] = 1; part.push_back(q); }
                    f32 total = 0.0f, front = 0.0f, high = 0.0f;
                    for (u32 j : part) { total += sp.area[j]; high += sp.area[j] * uv[j].y; if (l[j] == kFront) front += sp.area[j]; }
                    if (total < 0.02f * halfW * halfW || total > 1.2f * halfW * halfW || high > 0.0f) continue;
                    const u8 side = front > 0.3f * total ? kFront : kBehind;
                    if (taught) {
                        // O pedaço do chifre que a rede deixou escapar segue o resto dele.
                        u32 thing = 0;
                        for (u32 j : part) for (u32 q : near[j]) thing += spVis[q] && kind[q] == kThing;
                        if (thing >= 3) {
                            for (u32 j : part) {
                                kind[j] = kThing;
                                for (u32 q : near[j]) if (is(q) && !odd(q) && sp.line[q] >= 0.6f && std::fabs(uv[q].x) > 0.9f) kind[q] = kThing;
                            }
                            continue;
                        }
                    }
                    for (u32 j : part) {
                        l[j] = side;
                        // O traço em volta vai junto.
                        for (u32 q : near[j]) if (is(q) && !odd(q) && (sp.line[q] >= 0.6f || sp.color[q].l <= 18.0f) && std::fabs(uv[q].x) > 0.9f) l[q] = side;
                    }
                }
            }
        }
        for (u32 j = 0; j < N; ++j) if (is(j)) role[j] = l[j] == kBehind ? static_cast<u8>(kPartHairBack) : static_cast<u8>(kPartHairFront);
    }
    for (u32 j = 0; j < N; ++j) {
        if (!spVis[j]) continue;
        if (kind[j] == kBack) role[j] = kPartBackground;
        else if (kind[j] == kClothes) role[j] = kPartBody;
        else if (kind[j] == kThing) role[j] = kPartAccessory;
    }
    report(0.55f);

    // --- 3) Borda no pixel: filtro guiado pela imagem; o traço fica para o fim. ---
    std::vector<u8> label(n, kNone);
    {
        u8 used[kPartRoleCount] = {};
        for (u32 j = 0; j < N; ++j) if (role[j] < kPartRoleCount) used[role[j]] = 1;
        const i32 r = std::clamp(static_cast<i32>(std::lround(4.0f * std::max(unit, 0.6f))), 2, 24);
        Guided filter(lab, w, h, r, 1e-4f);
        std::vector<f32> best(n, -1e9f), mask(n), v;
        for (u32 k = 0; k < kPartRoleCount; ++k) {
            if (!used[k]) continue;
            for (usize i = 0; i < n; ++i) mask[i] = role[sp.id[i]] == k ? 1.0f : 0.0f;
            filter.run(mask, v);
            for (usize i = 0; i < n; ++i) if (vis[i] && v[i] > best[i]) { best[i] = v[i]; label[i] = static_cast<u8>(k); }
        }
        if (out.drawing) {
            // Traço: pertence a quem está mais à frente entre os vizinhos dele.
            const i32 reach = std::clamp(static_cast<i32>(std::lround(2.6f * unit)), 2, 10);
            std::vector<u8> solid = label, next = label;
            for (usize i = 0; i < n; ++i) if (line[i] > 0.45f) solid[i] = kNone;
            for (i32 y = 0; y < H; ++y)
                for (i32 x = 0; x < W; ++x) {
                    const usize i = static_cast<usize>(y) * w + static_cast<usize>(x);
                    if (!vis[i] || line[i] <= 0.45f) continue;
                    u32 count[kPartRoleCount] = {}, total = 0;
                    // O meio de um contorno grosso só vê tinta em volta: olha mais longe.
                    for (i32 wide = reach; !total && wide <= 4 * reach + 4; wide *= 2)
                        for (i32 ny = std::max(0, y - wide); ny <= std::min(H - 1, y + wide); ++ny)
                            for (i32 nx = std::max(0, x - wide); nx <= std::min(W - 1, x + wide); ++nx) {
                                const u8 q = solid[static_cast<usize>(ny) * w + static_cast<usize>(nx)];
                                if (q < kPartRoleCount) { ++count[q]; ++total; }
                            }
                    if (!total) continue;
                    i32 pick = -1;
                    for (i32 k = static_cast<i32>(kPartRoleCount); k-- > 0;)
                        if (count[k] * 7u >= total) { pick = k; break; }
                    // O fundo nunca fica com o traço do personagem.
                    if (pick == static_cast<i32>(kPartBackground))
                        for (u32 k = 1; k < kPartRoleCount; ++k) if (count[k] * 20u >= total) pick = static_cast<i32>(k);
                    if (pick >= 0) next[i] = static_cast<u8>(pick);
                }
            label.swap(next);
        }
        for (usize i = 0; i < n; ++i) {
            if (taught || label[i] != kPartHairFront || lock[sp.id[i]] > 0.4f) continue;
            const f32 x = static_cast<f32>(i % w) + 0.5f, y = static_cast<f32>(i / w) + 0.5f;
            const Vec2 q = face_uv(x, y);
            if (q.y > 0.5f && std::fabs(q.x) < 1.05f && signed_distance(oval, x, y) > 0.0f) label[i] = kPartHairBack;
        }
        // Migalhas: pedaço minúsculo entra no vizinho mais comum.
        std::vector<i32> id;
        std::vector<u32> area;
        if (out.drawing) {
            std::vector<u8> loose(n);
            for (usize i = 0; i < n; ++i) loose[i] = label[i] == kPartHairFront || label[i] == kPartHairBack;
            components(loose, w, h, id, area);
            std::vector<u8> thick = loose;
            const i32 core = std::max(2, static_cast<i32>(std::lround(7.0f * unit)));
            morph(thick, w, h, core, false);
            morph(thick, w, h, core + 1, true);
            std::vector<f32> zone(area.size(), 0.0f);
            for (usize i = 0; i < n; ++i)
                if (id[i] >= 0) zone[static_cast<usize>(id[i])] += eye_zone(static_cast<f32>(i % w) + 0.5f, static_cast<f32>(i / w) + 0.5f) / static_cast<f32>(area[static_cast<usize>(id[i])]);
            std::vector<u8> thin(n, 0);
            for (usize i = 0; i < n; ++i)
                thin[i] = loose[i] && !thick[i] && lab[i].l < 38.0f && eye_zone(static_cast<f32>(i % w) + 0.5f, static_cast<f32>(i / w) + 0.5f, 1.7f) < 1.0f;
            std::vector<i32> thinId;
            std::vector<u32> thinArea;
            components(thin, w, h, thinId, thinArea);
            std::vector<i32> x0(thinArea.size(), W), x1(thinArea.size(), 0);
            for (usize i = 0; i < n; ++i)
                if (thinId[i] >= 0) { const usize k = static_cast<usize>(thinId[i]); x0[k] = std::min(x0[k], static_cast<i32>(i % w)); x1[k] = std::max(x1[k], static_cast<i32>(i % w) + 1); }
            std::vector<u8> arcs(thinArea.size(), 0);
            for (usize k = 0; k < arcs.size(); ++k) arcs[k] = static_cast<f32>(x1[k] - x0[k]) > 0.8f * std::min(eyeE[0].x, eyeE[1].x);
            for (usize i = 0; i < n; ++i) {
                if (id[i] < 0) continue;
                const usize k = static_cast<usize>(id[i]);
                const f32 x = static_cast<f32>(i % w) + 0.5f, y = static_cast<f32>(i / w) + 0.5f;
                const bool alone = static_cast<f32>(area[k]) < 0.16f * halfW * halfW && zone[k] < 1.45f;
                // Cílio que encostou na franja: escuro onde o cabelo não é escuro.
                const bool ink = lab[i].l < 38.0f && hair.distance(lab[i]) > 14.0f && eye_zone(x, y, 1.3f) < 1.0f;
                // Arco fino e escuro em volta do olho, encostado numa mecha da mesma cor.
                const bool arc = thinId[i] >= 0 && arcs[static_cast<usize>(thinId[i])];
                if (alone || ink || arc) label[i] = kPartFace;
            }
        }
        const u32 crumb = static_cast<u32>(std::max(6.0f, 60.0f * unit * unit));
        std::vector<u8> m(n);
        for (u32 k = 0; k < kPartRoleCount; ++k) {
            if (!used[k]) continue;
            for (usize i = 0; i < n; ++i) m[i] = label[i] == k;
            components(m, w, h, id, area);
            std::vector<std::array<u32, kPartRoleCount>> near(area.size(), std::array<u32, kPartRoleCount>{});
            for (usize i = 0; i < n; ++i) {
                if (id[i] < 0 || area[static_cast<usize>(id[i])] >= crumb) continue;
                const auto see = [&](usize q) { const u8 t = label[q]; if (t != k && t < kPartRoleCount) ++near[static_cast<usize>(id[i])][t]; };
                if (i % w) see(i - 1);
                if (i % w + 1 < w) see(i + 1);
                if (i >= w) see(i - w);
                if (i + w < n) see(i + w);
            }
            for (usize i = 0; i < n; ++i) {
                if (id[i] < 0 || area[static_cast<usize>(id[i])] >= crumb) continue;
                const auto& c = near[static_cast<usize>(id[i])];
                const usize q = static_cast<usize>(std::max_element(c.begin(), c.end()) - c.begin());
                if (c[q]) label[i] = static_cast<u8>(q);
            }
        }
    }
    f32 pen = 1.0f;                 // meia largura comum do traço
    std::vector<u8> stroke(n, 0);   // traço fino (contorno)
    std::vector<u8> firm(n, 0);     // dono já decidido pela área ou pelo traço inteiro
    if (out.drawing) {
        // --- 3b) Num desenho quem separa os elementos é o traço. Cada área de tinta
        // chapada é de uma matéria só (a borda da orelha não é cabelo, a mecha ao lado
        // do pescoço não é pescoço), e o traço inteiro, com a borda suave dele, fica
        // com a peça que está na frente: partido ao meio, ele abria em pontinhos
        // quando as duas peças andavam.
        enum Matter : u8 { mBack = 0, mHair, mSkin, mBody, mThing, mCount };
        const auto matter = [](u8 l) -> u8 {
            switch (l) {
                case kPartBackground: return mBack;
                case kPartHairBack: case kPartHairFront: return mHair;
                case kPartFace: case kPartEars: case kPartNeck: return mSkin;
                case kPartBody: return mBody;
                case kPartAccessory: return mThing;
                default: return mCount;
            }
        };
        std::vector<u8> ink(n);
        // Faixa de sombra da própria pele ou do cabelo é mais escura que a volta, mas é tinta
        // chapada, não traço.
        for (usize i = 0; i < n; ++i) ink[i] = vis[i] && line[i] > 0.30f && !(lab[i].l > 50.0f && std::min(skin.distance(lab[i]), hair.empty() ? 99.0f : hair.distance(lab[i])) < 8.0f);
        const std::vector<f32> half = inner_distance(ink, w, h);
        // A meia largura comum do traço: a mediana das cristas.
        {
            // Cada crista pesa pela tinta que ela cobre: o chiado da textura tem muitas,
            // todas de 1 px, e não pode decidir a espessura do contorno.
            std::vector<f32> ridge;
            f64 whole = 0.0;
            for (i32 y = 1; y + 1 < H; ++y)
                for (i32 x = 1; x + 1 < W; ++x) {
                    const usize i = static_cast<usize>(y) * w + static_cast<usize>(x);
                    if (half[i] >= 1.0f && line[i] > 0.6f && half[i] >= half[i - 1] && half[i] >= half[i + 1] && half[i] >= half[i - w] && half[i] >= half[i + w]) { ridge.push_back(half[i]); whole += half[i]; }
                }
            if (ridge.size() > 20) {
                std::sort(ridge.begin(), ridge.end());
                f64 sum = 0.0;
                for (const f32 v : ridge) { sum += v; if (sum >= 0.5 * whole) { pen = clampf(v, 1.0f, 8.0f); break; } }
            }
        }
        // Mancha de tinta bem mais grossa que o traço (brinco, botão, meia preta) é um
        // objeto, não contorno.
        std::vector<u8> solid(n);
        const f32 thick = 1.8f * pen + 1.0f;
        for (usize i = 0; i < n; ++i) solid[i] = half[i] > thick;
        {
            const i32 back2 = static_cast<i32>(std::lround(0.8f * pen + 1.0f));
            std::vector<u8> grown = solid;
            for (i32 k = 0; k < back2; ++k) {
                std::vector<u8> was = grown;
                for (i32 y = 1; y + 1 < H; ++y)
                    for (i32 x = 1; x + 1 < W; ++x) {
                        const usize i = static_cast<usize>(y) * w + static_cast<usize>(x);
                        if (!was[i] && ink[i] && (was[i - 1] || was[i + 1] || was[i - w] || was[i + w])) grown[i] = 1;
                    }
            }
            solid.swap(grown);
        }
        for (usize i = 0; i < n; ++i) if (solid[i]) ink[i] = 0;
        stroke = ink;
        Flats flat = flat_regions(lab, vis, ink, w, h, std::max(1.2f * pen, 1.5f));
        // Um objeto de tinta é uma área só, com os brilhos dentro dele.
        {
            std::vector<i32> id;
            std::vector<u32> area;
            components(solid, w, h, id, area);
            const i32 base = static_cast<i32>(flat.area.size());
            flat.area.resize(flat.area.size() + area.size(), 0);
            flat.color.resize(flat.area.size());
            flat.spread.resize(flat.area.size(), 0.0f);
            flat.core.resize(flat.area.size(), 99.0f);
            for (usize i = 0; i < n; ++i) {
                if (id[i] < 0) continue;
                if (flat.id[i] >= 0 && flat.id[i] < base) --flat.area[static_cast<usize>(flat.id[i])];
                const usize k = static_cast<usize>(base + id[i]);
                flat.id[i] = static_cast<i32>(k);
                ++flat.area[k];
                flat.color[k].l += lab[i].l / static_cast<f32>(area[static_cast<usize>(id[i])]);
                flat.color[k].a += lab[i].a / static_cast<f32>(area[static_cast<usize>(id[i])]);
                flat.color[k].b += lab[i].b / static_cast<f32>(area[static_cast<usize>(id[i])]);
            }
            const usize F = flat.area.size();
            const i32 reach = static_cast<i32>(std::lround(2.6f * pen + 3.0f));
            const f32 unitArea = halfW * halfW;
            const u32 least = static_cast<u32>(std::max(8.0f, 0.0006f * unitArea));
            // Um pingo de cor não decide nada: segue o traço em volta.
            // Nem a borda suave do traço, que é uma tira sem miolo.
            for (usize i = 0; i < n; ++i) if (flat.id[i] >= 0 && (flat.area[static_cast<usize>(flat.id[i])] < least || flat.core[static_cast<usize>(flat.id[i])] < 1.9f)) flat.id[i] = -1;
            // Cada rodada usa os vizinhos que a anterior acertou.
            for (u32 turn = 0; turn < 8; ++turn) {
            std::vector<std::array<u32, kPartRoleCount>> votes(F, std::array<u32, kPartRoleCount>{}), round(F, std::array<u32, kPartRoleCount>{});
            std::vector<Vec2> mid(F);
            std::vector<f32> eyes(F, 0.0f), fine(F, 0.0f);   // `fine` = o que a rede vê de olho, boca, óculos, chapéu ou objeto
            for (usize i = 0; i < n; ++i) {
                if (flat.id[i] < 0) continue;
                const usize k = static_cast<usize>(flat.id[i]);
                const f32 fx = static_cast<f32>(i % w) + 0.5f, fy = static_cast<f32>(i / w) + 0.5f, q = 1.0f / static_cast<f32>(std::max(flat.area[k], 1u));
                if (label[i] < kPartRoleCount) ++votes[k][label[i]];
                mid[k] = mid[k] + Vec2{fx, fy} * q;
                if (eye_zone(fx, fy, 1.15f) < 1.0f) eyes[k] += q;
                if (taught) {
                    const auto& a = seen14[sp.id[i]];
                    fine[k] += q * (a[kAnimeEyes] + a[kAnimeMouth] + a[kAnimeGlasses] + a[kAnimeHeadwear] + a[kAnimeObject]);
                }
            }
            // Quem está do outro lado do traço em volta de cada área.
            for (i32 y = 0; y < H; ++y)
                for (i32 x = 0; x < W; ++x) {
                    const usize i = static_cast<usize>(y) * w + static_cast<usize>(x);
                    if (flat.id[i] < 0) continue;
                    const usize k = static_cast<usize>(flat.id[i]);
                    for (const auto& d : {std::array<i32, 2>{reach, 0}, {-reach, 0}, {0, reach}, {0, -reach}, {reach / 2, 0}, {-reach / 2, 0}, {0, reach / 2}, {0, -reach / 2}}) {
                        const i32 nx = x + d[0], ny = y + d[1];
                        if (nx < 0 || ny < 0 || nx >= W || ny >= H) continue;
                        const usize j = static_cast<usize>(ny) * w + static_cast<usize>(nx);
                        if (flat.id[j] >= 0 && flat.id[j] != flat.id[i] && label[j] < kPartRoleCount) ++round[k][label[j]];
                    }
                }
            std::vector<u8> to(F, kNone);
            for (usize k = 0; k < F; ++k) {
                const f32 area2 = static_cast<f32>(flat.area[k]);
                if (flat.area[k] < least || eyes[k] > 0.5f) continue;
                f32 share[mCount] = {}, sum = 0.0f, ringSum = 0.0f;
                for (u32 r = 0; r < kPartRoleCount; ++r) {
                    const u8 m = matter(static_cast<u8>(r));
                    if (m < mCount) { share[m] += static_cast<f32>(votes[k][r]); sum += static_cast<f32>(votes[k][r]); }
                    ringSum += static_cast<f32>(round[k][r]);
                }
                if (sum <= 0.0f) continue;
                for (f32& v : share) v /= sum;
                const bool blob = static_cast<i32>(k) >= base;
                const Vec2 q = face_uv(mid[k].x, mid[k].y);
                const f32 hd = hair.empty() ? 99.0f : hair.distance(flat.color[k]), sd = skin.distance(flat.color[k]), cd = clothes.empty() ? 99.0f : clothes.distance(flat.color[k]);
                // Qual das tintas do personagem é esta, uma contra a outra; longe de todas, a cor não fala.
                const f32 e0 = std::exp(-hd / 5.0f), e1 = std::exp(-sd / 5.0f), e2 = std::exp(-cd / 5.0f);
                const f32 side = std::fabs(q.x);
                // A rede de desenhos já decidiu esta área: a cor não desfaz (o laço vermelho num
                // cabelo que também tem vermelho).
                const bool told = taught && *std::max_element(share, share + mCount) > 0.6f;
                const f32 sure = blob || told || flat.spread[k] > 8.0f ? 0.0f : (taught ? 0.4f : 1.5f) * std::exp(-std::max(std::min(hd, sd) - 10.0f, 0.0f) / 10.0f);
                f32 score[mCount] = {share[mBack], share[mHair] + sure * e0 / std::max(e0 + e1, 1e-20f), share[mSkin] + sure * e1 / std::max(e0 + e1, 1e-20f),
                                     share[mBody] + sure * std::max(0.6f * e1, e2) / std::max(e0 + e1 + e2, 1e-20f), share[mThing]};
                const f32 ringHair = static_cast<f32>(round[k][kPartHairBack] + round[k][kPartHairFront]), ringSkin = static_cast<f32>(round[k][kPartFace] + round[k][kPartEars] + round[k][kPartNeck]);
                // O fundo e a roupa só mudam pela maioria: a cor deles pode ser qualquer uma.
                if (share[mHair] < 0.02f && !(hd < 7.0f && sd > 1.6f * hd + 3.0f && (q.y < 1.6f || ringHair > 0.02f * ringSum))) score[mHair] = 0.0f;
                if (share[mSkin] < 0.02f && !(hd > 8.0f && hd > 1.6f * sd + 3.0f && (ringSkin > 0.02f * ringSum || (sd < 6.0f && side > 0.85f && side < 1.75f && std::fabs(q.y - 0.2f) < 0.7f)))) score[mSkin] = 0.0f;
                // A sombra preta embaixo do queixo é do pescoço, mesmo com cabelo preto.
                const bool shade = side < 0.42f && q.y > 0.75f && q.y < 1.6f && share[mSkin] > 0.5f && ringHair < 0.25f * ringSum && sd > 25.0f && area2 > 0.01f * unitArea;
                if (shade) { to[k] = kPartNeck; continue; }
                // Longe da cor da pele e bem mais perto da do cabelo ou da roupa: o miolo escuro
                // do cabelo e o capuz não são pescoço.
                if (!blob && !told && sd > 25.0f) {
                    if (hd + 15.0f < sd && hd <= cd && ringHair > 0.02f * ringSum) { score[mHair] = std::max(score[mHair], 1.1f); score[mSkin] *= 0.5f; }
                    else if (cd + 15.0f < sd && cd < hd && round[k][kPartBody] + votes[k][kPartBody] > 0) { score[mBody] = std::max(score[mBody], 1.1f); score[mSkin] *= 0.5f; }
                }
                // Roupa só chega onde já há roupa encostada: o brilho da mecha não vira pano.
                if (share[mBody] < 0.02f && round[k][kPartBody] == 0) score[mBody] = 0.0f;
                // Gola da cor do cabelo continua roupa.
                if (share[mBody] > 0.5f && ringHair < 2.0f * static_cast<f32>(round[k][kPartBody])) score[mHair] = share[mHair];
                if (share[mBack] > 0.5f) score[mHair] = score[mSkin] = score[mBody] = 0.0f;
                u8 win = static_cast<u8>(std::max_element(score, score + mCount) - score);
                // Mecha fina, da mesma tinta do cabelo e longe das outras: em desenho simples a
                // rede a toma por rosto, pescoço ou roupa, e ali a cor não deixa dúvida.
                // A sombra dentro da gola, cercada de roupa, continua roupa.
                if (taught && !blob && (win == mSkin || (win == mBody && static_cast<f32>(round[k][kPartBody]) < 0.08f * ringSum)) && hd < 5.0f && sd > hd + 12.0f && cd > hd + 12.0f && flat.spread[k] < 8.0f && fine[k] < 0.3f && q.y < 2.2f) {
                    win = mHair;
                    share[mHair] = std::min(share[mHair], 0.99f);
                }
                // Brinco: objeto pequeno pendurado na orelha anda com ela.
                if (area2 < 0.10f * unitArea && side > 0.65f && side < 1.6f && q.y > -0.4f && q.y < 1.35f && round[k][kPartEars] + votes[k][kPartEars] > 0
                    && (blob || std::min(hd, sd) > (share[win] < 0.75f ? 8.0f : 24.0f)) && share[mBack] < 0.5f) { to[k] = kPartEars; continue; }
                // Sobrancelha pintada da cor do cabelo: pequena, deitada, com rosto em volta.
                if (win == mHair && area2 < 0.06f * unitArea && signed_distance(oval, mid[k].x, mid[k].y) < -0.06f * halfW && q.y > -0.75f && q.y < 0.1f
                    && static_cast<f32>(round[k][kPartFace]) > 0.5f * ringSum) { to[k] = kPartFace; continue; }
                if (share[win] > 0.995f && win != mSkin) continue;
                // O papel dentro da matéria: o que já tem mais votos nela; sem voto, o vizinho.
                const auto pick = [&](std::initializer_list<u32> roles, const std::array<u32, kPartRoleCount>& v) {
                    u32 best = 0;
                    u8 r0 = kNone;
                    for (const u32 r : roles) if (v[r] > best) { best = v[r]; r0 = static_cast<u8>(r); }
                    return r0;
                };
                u8 r = kNone;
                if (win == mHair) {
                    r = pick({kPartHairBack, kPartHairFront}, votes[k]);
                    if (share[mHair] < 0.02f || r == kNone) r = q.y > 0.6f || side > 1.1f ? kPartHairBack : kPartHairFront;
                } else if (win == mSkin) {
                    r = share[mSkin] > 0.02f ? pick({kPartFace, kPartEars, kPartNeck}, votes[k]) : pick({kPartFace, kPartEars, kPartNeck, kPartBody}, round[k]);
                    if (side > 0.8f && q.y > -0.8f && q.y < 0.95f && (votes[k][kPartEars] + round[k][kPartEars] > 0 || share[mSkin] < 0.02f)) r = kPartEars;
                } else if (win == mBody) r = kPartBody;
                else if (win == mThing) r = kPartAccessory;
                else if (win == mBack) r = share[mBack] > 0.6f ? static_cast<u8>(kPartBackground) : kNone;
                // No meio do rosto não existe pescoço, e pele lisa entre as mechas é a testa.
                if (taught && signed_distance(oval, mid[k].x, mid[k].y) < -0.08f * halfW && face_uv(mid[k].x, mid[k].y).y < 0.45f) {
                    const Lab tone = flat.color[k];
                    const bool bare = !hair.empty() && skin.distance(tone) < 12.0f && hair.distance(tone) > skin.distance(tone) + 12.0f;
                    if (r == kPartNeck || r == kPartBody || (bare && (r == kPartHairFront || r == kPartHairBack))) r = kPartFace;
                }
                to[k] = r;
            }
            if (turn == 0 && std::getenv("AUREA_TRACE")) std::fprintf(stderr, "areas: %zu (%zu de tinta) traco %.1f\n", F, area.size(), static_cast<f64>(pen));
            if (taught)
                for (usize i = 0; i < n; ++i) {
                    if (label[i] != kPartNeck) continue;
                    const f32 fx = static_cast<f32>(i % w) + 0.5f, fy = static_cast<f32>(i / w) + 0.5f;
                    if (signed_distance(oval, fx, fy) < -0.08f * halfW && face_uv(fx, fy).y < 0.45f) label[i] = kPartFace;
                }
            std::vector<u8> next = label;
            for (usize i = 0; i < n; ++i) {
                if (flat.id[i] < 0) continue;
                const u8 r = to[static_cast<usize>(flat.id[i])];
                firm[i] = 1;
                if (r == kNone) continue;
                // Rosto e orelha: quem separa os dois é o traço. O que passa dele, dentro de
                // uma área só, é sobra do corte da rede.
                if ((label[i] == kPartEars && r == kPartFace) || (label[i] == kPartFace && r == kPartEars)) {
                    const auto& v = votes[static_cast<usize>(flat.id[i])];
                    const u32 mine = v[label[i]], other = v[r];
                    if (mine * 3u < other) { next[i] = r; continue; }
                }
                // Pescoço que se abre no rosto sem traço no meio (perfil): o trecho da rede que
                // era do corpo, abaixo do queixo, é pescoço; no rosto ele descolava da gola.
                if (label[i] == kPartBody && r == kPartFace) {
                    const f32 fx = static_cast<f32>(i % w) + 0.5f, fy = static_cast<f32>(i / w) + 0.5f;
                    if (face_uv(fx, fy).y > 0.7f && signed_distance(oval, fx, fy) > 0.0f) { next[i] = kPartNeck; continue; }
                }
                // Rosto, pescoço e corpo da mesma tinta, sem traço no meio, continuam separados.
                if (label[i] < kPartRoleCount && matter(label[i]) == matter(r) && !((r == kPartEars || r == kPartNeck) && std::min(hair.empty() ? 99.0f : hair.distance(flat.color[static_cast<usize>(flat.id[i])]), skin.distance(flat.color[static_cast<usize>(flat.id[i])])) > 24.0f)) continue;
                next[i] = r;
            }
            // O traço: do mais à frente entre as áreas encostadas NELE.
            std::vector<f32> wide = half;
            extreme(wide, w, h, std::max(1, static_cast<i32>(std::lround(pen))), true);
            // Orelha contra a franja: o traço entre as duas é de quem está na frente, e quem está
            // na frente tem o lado convexo. Uma decisão só por orelha, para não rasgar o traço.
            bool earAhead[2] = {false, false};
            if (taught) {
                f64 frac[2] = {0.0, 0.0};
                u32 seen[2] = {0, 0};
                const i32 near2 = std::max(3, static_cast<i32>(std::lround(1.5f * pen))), R = std::max(near2 + 2, static_cast<i32>(std::lround(0.18f * halfW))), hop = std::max(1, R / 12);
                const auto who = [&](i32 x, i32 y) -> u8 {
                    if (x < 0 || y < 0 || x >= W || y >= H) return kNone;
                    const usize j = static_cast<usize>(y) * w + static_cast<usize>(x);
                    return flat.id[j] >= 0 ? next[j] : kNone;
                };
                for (i32 y = 0; y < H; y += 2)
                    for (i32 x = 0; x < W; x += 2) {
                        if (!ink[static_cast<usize>(y) * w + static_cast<usize>(x)]) continue;
                        bool ear = false, lockHere = false;
                        for (const auto& d : {std::array<i32, 2>{near2, 0}, {-near2, 0}, {0, near2}, {0, -near2}}) {
                            const u8 v = who(x + d[0], y + d[1]);
                            ear |= v == kPartEars;
                            lockHere |= v == kPartHairFront;
                        }
                        if (!ear || !lockHere) continue;
                        u32 e = 0, l = 0;
                        for (i32 dy = -R; dy <= R; dy += hop)
                            for (i32 dx = -R; dx <= R; dx += hop) {
                                if (dx * dx + dy * dy > R * R) continue;
                                const u8 v = who(x + dx, y + dy);
                                e += v == kPartEars;
                                l += v == kPartHairFront;
                            }
                        const usize k = face_uv(static_cast<f32>(x), static_cast<f32>(y)).x < 0.0f ? 0 : 1;
                        frac[k] += static_cast<f64>(e) / std::max(e + l, 1u);
                        ++seen[k];
                    }
                for (usize k = 0; k < 2; ++k) earAhead[k] = seen[k] > 6 && frac[k] < 0.44 * seen[k];
                if (turn == 0 && std::getenv("AUREA_TRACE")) std::fprintf(stderr, "orelha na frente: %.2f (%u) %.2f (%u)\n", frac[0] / std::max(seen[0], 1u), seen[0], frac[1] / std::max(seen[1], 1u), seen[1]);
            }
            std::vector<u8> lone(n, 0);   // tinta sem área lisa por perto: ninguém votou nela
            for (u32 pass = 0; pass < 2; ++pass) {
            if (pass == 1) {
                // Na ponta da mecha os dois lados do contorno se juntam e não sobra área lisa
                // para votar: o resto curto do traço é de quem desenha o traço que chega nele.
                std::vector<i32> group(n, -1);
                std::vector<usize> part;
                for (usize s = 0; s < n; ++s) {
                    if (!ink[s] || !vis[s] || group[s] >= 0 || next[s] >= kPartRoleCount) continue;
                    if (eye_zone(static_cast<f32>(s % w) + 0.5f, static_cast<f32>(s / w) + 0.5f, 1.3f) < 1.0f) continue;
                    part.assign(1, s);
                    group[s] = static_cast<i32>(s);
                    std::array<u32, kPartRoleCount> touch{};
                    usize alone = 0;
                    u32 own = 0, seen = 0, alike = 0;   // encostos no traço alheio, e os da mesma tinta
                    for (usize k = 0; k < part.size(); ++k) {
                        const usize i = part[k];
                        alone += lone[i];
                        const i32 x = static_cast<i32>(i % w), y = static_cast<i32>(i / w);
                        for (i32 ny = std::max(0, y - 1); ny <= std::min(H - 1, y + 1); ++ny)
                            for (i32 nx = std::max(0, x - 1); nx <= std::min(W - 1, x + 1); ++nx) {
                                const usize j = static_cast<usize>(ny) * w + static_cast<usize>(nx);
                                if (!ink[j] || !vis[j] || next[j] >= kPartRoleCount) continue;
                                if (next[j] == next[s] && lone[j] == lone[s]) { if (group[j] < 0) { group[j] = static_cast<i32>(s); part.push_back(j); } }
                                else if (!lone[j]) {
                                    ++(next[j] != next[s] ? touch[next[j]] : own);
                                    if (next[j] != next[s]) { ++seen; alike += dist(lab[i], lab[j]) < 12.0f; }
                                }
                            }
                    }
                    const f32 most = (alone ? 40.0f : alike * 2u > seen ? 16.0f : 8.0f) * pen * pen;
                    if (static_cast<f32>(part.size()) > most) continue;
                    const usize best = static_cast<usize>(std::max_element(touch.begin(), touch.end()) - touch.begin());
                    // Já é do traço que continua (ou da volta anterior): fica.
                    if (alone && own >= 2 && (touch[best] < 2 || best < next[s])) {
                        for (const usize i : part) { firm[i] = 1; lone[i] = 0; }
                        continue;
                    }
                    if (touch[best] < 2 || best == kPartBackground || (best < next[s] && (!alone || next[s] == kPartBody))) continue;
                    for (const usize i : part) { next[i] = static_cast<u8>(best); firm[i] = 1; lone[i] = 0; }
                }
                // Imagem borrada: a borda mole afasta a área lisa do traço. Ele procura mais
                // longe, e vale o mais à frente entre os que aparecem juntos.
                const std::vector<u8> still = lone;
                for (i32 y = 0; y < H; ++y)
                    for (i32 x = 0; x < W; ++x) {
                        const usize i = static_cast<usize>(y) * w + static_cast<usize>(x);
                        if (!still[i]) continue;
                        const i32 r = static_cast<i32>(std::ceil(2.0f * pen + 5.5f));
                        i32 nearest[kPartRoleCount], first = 1 << 20;
                        std::fill(std::begin(nearest), std::end(nearest), 1 << 20);
                        for (i32 ny = std::max(0, y - r); ny <= std::min(H - 1, y + r); ++ny)
                            for (i32 nx = std::max(0, x - r); nx <= std::min(W - 1, x + r); ++nx) {
                                const usize j = static_cast<usize>(ny) * w + static_cast<usize>(nx);
                                const i32 d2 = (nx - x) * (nx - x) + (ny - y) * (ny - y);
                                if (d2 > r * r || flat.id[j] < 0 || next[j] >= kPartRoleCount) continue;
                                nearest[next[j]] = std::min(nearest[next[j]], d2);
                                first = std::min(first, d2);
                            }
                        if (first > r * r) continue;
                        const f32 until = std::sqrt(static_cast<f32>(first)) + 1.2f * pen + 1.0f;
                        // O dono que a rede deu está ao alcance e na frente do mais perto: é dele.
                        if (label[i] < kPartRoleCount && label[i] > kPartBackground && nearest[label[i]] <= r * r) {
                            bool ahead = true;
                            for (u32 k = label[i] + 1u; k < kPartRoleCount; ++k) ahead = ahead && static_cast<f32>(nearest[k]) > until * until;
                            if (ahead) { next[i] = label[i]; firm[i] = 1; lone[i] = 0; continue; }
                        }
                        for (i32 k = static_cast<i32>(kPartRoleCount); k-- > 1;)
                            if (static_cast<f32>(nearest[k]) <= until * until) { next[i] = static_cast<u8>(k); firm[i] = 1; lone[i] = 0; break; }
                    }
            }
            for (i32 y = 0; y < H; ++y)
                for (i32 x = 0; x < W; ++x) {
                    const usize i = static_cast<usize>(y) * w + static_cast<usize>(x);
                    if (!vis[i] || flat.id[i] >= 0 || (ink[i] != 0) == (pass == 1)) continue;
                    const f32 fx = static_cast<f32>(x) + 0.5f, fy = static_cast<f32>(y) + 0.5f;
                    if (eye_zone(fx, fy, 1.3f) < 1.0f) continue;
                    const f32 far = clampf(2.0f * std::min(wide[i], thick) + 1.5f, 2.5f, 12.0f);
                    const i32 r = static_cast<i32>(std::ceil(far));
                    u32 count[kPartRoleCount] = {};
                    i32 nearest[kPartRoleCount], like = -1, likeAt = 1 << 20;
                    std::fill(std::begin(nearest), std::end(nearest), 1 << 20);
                    bool drawn = ink[i] != 0;
                    for (i32 ny = std::max(0, y - r); ny <= std::min(H - 1, y + r); ++ny)
                        for (i32 nx = std::max(0, x - r); nx <= std::min(W - 1, x + r); ++nx) {
                            const i32 dx = nx - x, dy = ny - y;
                            const usize j = static_cast<usize>(ny) * w + static_cast<usize>(nx);
                            if (static_cast<f32>(dx * dx + dy * dy) > far * far) continue;
                            if (dx * dx + dy * dy <= 2 && ink[j]) drawn = true;
                            if (flat.id[j] < 0 || next[j] >= kPartRoleCount) continue;
                            const i32 d2 = dx * dx + dy * dy;
                            ++count[next[j]];
                            nearest[next[j]] = std::min(nearest[next[j]], d2);
                            if (ink[i] && d2 < likeAt && dist(lab[i], flat.color[static_cast<usize>(flat.id[j])]) < 8.0f) { likeAt = d2; like = next[j]; }
                        }
                    if (!ink[i]) {
                        // A borda suave: de quem tem a cor mais parecida, a área ou o traço. A
                        // divisa cai no meio dela, e o recorte separa as duas cores.
                        f32 best = 1e9f, tint = 1e9f, thickest = 0.0f;
                        usize of = i, trunk = i;
                        for (i32 ny = std::max(0, y - 3); ny <= std::min(H - 1, y + 3); ++ny)
                            for (i32 nx = std::max(0, x - 3); nx <= std::min(W - 1, x + 3); ++nx) {
                                const usize j = static_cast<usize>(ny) * w + static_cast<usize>(nx);
                                if (flat.id[j] >= 0) {
                                    const f32 d = dist(lab[i], flat.color[static_cast<usize>(flat.id[j])]) + 0.5f * static_cast<f32>(std::abs(nx - x) + std::abs(ny - y));
                                    if (d < best) { best = d; of = j; }
                                } else if (ink[j] && std::max(std::abs(nx - x), std::abs(ny - y)) <= 2 && half[j] > thickest) { thickest = half[j]; tint = dist(lab[i], lab[j]); trunk = j; }
                            }
                        if (best < tint && best < 30.0f && next[of] < kPartRoleCount) { next[i] = next[of]; firm[i] = 1; continue; }
                        if (trunk != i && firm[trunk]) { next[i] = next[trunk]; firm[i] = 1; continue; }
                    }
                    if (!drawn) {
                        // Borda de cor sem traço: fica com quem já é vizinho dela.
                        if (label[i] < kPartRoleCount && count[label[i]]) continue;
                    }
                    i32 pick = -1;
                    for (i32 k = static_cast<i32>(kPartRoleCount); k-- > 1;) if (count[k] >= 3u) { pick = k; break; }
                    if (pick == static_cast<i32>(kPartHairFront) && count[kPartEars] >= 3u && earAhead[face_uv(fx, fy).x < 0.0f ? 0 : 1]) pick = static_cast<i32>(kPartEars);
                    // O canto de uma sombra escura, fino demais para ser área, é da sombra: do da
                    // frente é só o que está à distância de um traço dele.
                    if (pick > 0 && like > 0 && like != pick && likeAt < nearest[pick] && static_cast<f32>(nearest[pick]) > (1.6f * pen + 1.5f) * (1.6f * pen + 1.5f)) pick = like;
                    // Só se vê quem está atrás do dono atual, e a tinta não é dele: a borda larga e
                    // escura da manga sobre o cabelo. O dono está mais longe; a busca longa o acha.
                    if (pick > 0 && ink[i] && label[i] < kPartRoleCount && static_cast<i32>(label[i]) > pick && !count[label[i]] && like != pick) pick = -1;
                    if (pick > 0) { next[i] = static_cast<u8>(pick); firm[i] = drawn; }
                    else lone[i] = 1;
                }
            }
            // O resto da borda mole segue o vizinho já decidido de cor mais parecida.
            for (u32 step = 0; step < 4; ++step) {
                const std::vector<u8> still = lone, was = next;
                for (i32 y = 1; y + 1 < H; ++y)
                    for (i32 x = 1; x + 1 < W; ++x) {
                        const usize i = static_cast<usize>(y) * w + static_cast<usize>(x);
                        if (!still[i]) continue;
                        f32 best = 1e9f;
                        for (i32 ny = y - 1; ny <= y + 1; ++ny)
                            for (i32 nx = x - 1; nx <= x + 1; ++nx) {
                                const usize j = static_cast<usize>(ny) * w + static_cast<usize>(nx);
                                if (still[j] || !vis[j] || was[j] >= kPartRoleCount || (!firm[j] && flat.id[j] < 0)) continue;
                                const f32 d = dist(lab[i], lab[j]);
                                if (d < best) { best = d; next[i] = was[j]; lone[i] = 0; }
                            }
                        if (!lone[i]) firm[i] = 1;
                    }
            }
            const bool same = next == label;
            label.swap(next);
            if (same) break;
            }
            // O aro que sobrou em volta do brinco é do brinco, que anda com a orelha.
            std::vector<u8> ring(n);
            for (usize i = 0; i < n; ++i) ring[i] = label[i] == kPartAccessory || label[i] == kPartEars;
            std::vector<i32> rid;
            std::vector<u32> rarea;
            components(ring, w, h, rid, rarea);
            std::vector<u32> ears(rarea.size(), 0);
            for (usize i = 0; i < n; ++i) if (rid[i] >= 0 && label[i] == kPartEars) ++ears[static_cast<usize>(rid[i])];
            for (usize i = 0; i < n; ++i)
                if (rid[i] >= 0 && label[i] == kPartAccessory && ears[static_cast<usize>(rid[i])] * 10u > rarea[static_cast<usize>(rid[i])] * 7u) { label[i] = kPartEars; firm[i] = 1; }
        }
    }
    report(0.65f);

    // Depois de todas as passadas: pescoço preso na testa é rosto.
    if (taught)
        for (usize i = 0; i < n; ++i) {
            if (label[i] != kPartNeck && label[i] != kPartBody) continue;
            const f32 fx = static_cast<f32>(i % w) + 0.5f, fy = static_cast<f32>(i / w) + 0.5f, in = signed_distance(oval, fx, fy) / halfW;
            const Vec2 q = face_uv(fx, fy);
            // O queixo debaixo de uma boca enorme também é rosto: abre e vira com ela.
            if (label[i] == kPartNeck && in < -0.04f && q.y < 1.0f && skin.distance(lab[i]) < 16.0f) { label[i] = kPartFace; continue; }
            if (q.y < 0.45f && in < (label[i] == kPartNeck && std::fabs(q.x) < 0.85f ? 0.35f : -0.08f) && skin.distance(lab[i]) < 16.0f) label[i] = kPartFace;
        }
    // E "rosto" que passa do queixo e chega na roupa é pescoço: colado na cabeça, ele
    // descolava da gola e abria um vão quando ela inclinava.
    if (taught && out.drawing) {
        std::vector<u8> m(n, 0);
        for (usize i = 0; i < n; ++i) {
            if (label[i] != kPartFace) continue;
            const f32 fx = static_cast<f32>(i % w) + 0.5f, fy = static_cast<f32>(i / w) + 0.5f;
            m[i] = face_uv(fx, fy).y > 0.7f && signed_distance(oval, fx, fy) > 0.0f;
        }
        std::vector<i32> id;
        std::vector<u32> area;
        components(m, w, h, id, area);
        std::vector<u32> rests(area.size(), 0);   // colunas em que o trecho pousa na roupa
        std::vector<i32> column(w, -1);           // e qual trecho pousa em cada uma: a tira do maxilar, ao lado, segue no rosto
        const u32 reach = static_cast<u32>(std::max(2, static_cast<i32>(std::lround(0.06f * halfW))));
        for (u32 x = 0; x < w; ++x)
            for (u32 y = h; y-- > 0;) {
                const usize i = static_cast<usize>(y) * w + x;
                if (id[i] < 0) continue;
                for (u32 k = 1; k <= reach && y + k < h; ++k)
                    if (label[i + static_cast<usize>(k) * w] == kPartBody) { ++rests[static_cast<usize>(id[i])]; column[x] = id[i]; break; }
                break;
            }
        const auto stands = [&](u32 x, i32 k) {
            for (u32 q = x > reach ? x - reach : 0; q <= std::min(x + reach, w - 1); ++q) if (column[q] == k) return true;
            return false;
        };
        for (usize i = 0; i < n; ++i)
            if (id[i] >= 0 && stands(static_cast<u32>(i % w), id[i]) && static_cast<f32>(rests[static_cast<usize>(id[i])]) > 0.2f * halfW && static_cast<f32>(area[static_cast<usize>(id[i])]) > 0.02f * halfW * halfW) label[i] = kPartNeck;
    }

    // --- 4) Olhos, boca, sobrancelhas, nariz e óculos, pixel a pixel. ---
    const auto at = [&](i32 x, i32 y) { return static_cast<usize>(y) * w + static_cast<usize>(x); };
    struct Box { i32 x0, y0, x1, y1; };
    const auto box = [&](f32 x0, f32 y0, f32 x1, f32 y1) {
        return Box{std::clamp(static_cast<i32>(std::floor(x0)), 0, W), std::clamp(static_cast<i32>(std::floor(y0)), 0, H),
                   std::clamp(static_cast<i32>(std::ceil(x1)), 0, W), std::clamp(static_cast<i32>(std::ceil(y1)), 0, H)};
    };
    const auto centroid = [](const std::vector<Vec2>& p) { Vec2 c{}; for (const Vec2& q : p) c = c + q; return c * (1.0f / static_cast<f32>(p.size())); };
    // Orelha magra demais é só a borda do rosto virado.
    {
        std::vector<u8> m(n);
        for (usize i = 0; i < n; ++i) m[i] = label[i] == kPartEars;
        std::vector<i32> id;
        std::vector<u32> area;
        components(m, w, h, id, area);
        std::vector<i32> y0(area.size(), H), y1(area.size(), 0);
        for (usize i = 0; i < n; ++i) if (id[i] >= 0) { const usize k = static_cast<usize>(id[i]); y0[k] = std::min(y0[k], static_cast<i32>(i / w)); y1[k] = std::max(y1[k], static_cast<i32>(i / w) + 1); }
        for (usize i = 0; i < n; ++i)
            if (id[i] >= 0) {
                const usize k = static_cast<usize>(id[i]);
                if (static_cast<f32>(area[k]) < 0.14f * halfW * static_cast<f32>(std::max(y1[k] - y0[k], 1))) label[i] = kPartFace;
            }
    }
    const auto skinD = [&](usize i) { return skin.distance(lab[i]); };
    const auto onFace = [&](usize i) { return label[i] == kPartFace; };
    const i32 px = std::max(1, static_cast<i32>(std::lround(unit)));
    if (out.drawing) {
        // Óculos: traço FINO de uma cor só, da ponte do nariz até os dois olhos.
        const Vec2 c0 = centroid(eye[0]), c1 = centroid(eye[1]), bridge = (c0 + c1) * 0.5f;
        const f32 span = std::hypot(c1.x - c0.x, c1.y - c0.y);
        const Box b = box(bridge.x - 1.15f * span, bridge.y - 0.55f * span, bridge.x + 1.15f * span, bridge.y + 0.6f * span);
        std::vector<u8> off(n, 0);
        for (i32 y = b.y0; y < b.y1; ++y) for (i32 x = b.x0; x < b.x1; ++x) { const usize i = at(x, y); off[i] = onFace(i) && skinD(i) > 7.0f; }
        // A dobra da pálpebra fica acima da armação: não é óculos (a menos que tenha a cor dela).
        std::vector<u8> fold(n, 0);
        for (u32 e = 0; e < 2; ++e)
            for (i32 y = b.y0; y < std::min(b.y1, static_cast<i32>(eyeC[e].y - 1.25f * eyeE[e].x)); ++y)
                for (i32 x = e ? static_cast<i32>(bridge.x) : b.x0; x < (e ? b.x1 : static_cast<i32>(bridge.x)); ++x) { const usize i = at(x, y); fold[i] = off[i]; off[i] = 0; }
        std::vector<u8> thick = off;
        const i32 frame = std::max(2, static_cast<i32>(std::ceil(4.6f * unit)));
        morph(thick, w, h, frame, false);
        morph(thick, w, h, frame + 1, true);
        std::vector<Lab> mid3;
        for (i32 y = static_cast<i32>(bridge.y - 0.2f * span); y < static_cast<i32>(bridge.y + 0.25f * span); ++y)
            for (i32 x = static_cast<i32>(bridge.x - 0.12f * span); x < static_cast<i32>(bridge.x + 0.12f * span); ++x)
                if (x >= 0 && y >= 0 && x < W && y < H && off[at(x, y)] && !thick[at(x, y)]) mid3.push_back(lab[at(x, y)]);
        if (static_cast<f32>(mid3.size()) > 0.2f * span) {
            const Palette tint = palette(mid3, 4, 0.10f);
            std::vector<u8> m(n, 0);
            for (i32 y = b.y0; y < b.y1; ++y)
                for (i32 x = b.x0; x < b.x1; ++x) {
                    const usize i = at(x, y);
                    const f32 e = tint.distance(lab[i]);
                    if (fold[i] && e < 8.0f) off[i] = 1;
                    m[i] = off[i] && ((!thick[i] && e < 16.0f) || e < 11.0f);
                }
            std::vector<u8> joined = m;
            morph(joined, w, h, px, true);
            std::vector<i32> id;
            std::vector<u32> area;
            components(joined, w, h, id, area);
            // O pedaço que passa pela ponte e chega aos dois olhos.
            i32 pick = -1;
            std::vector<std::array<u32, 3>> reach(area.size(), std::array<u32, 3>{});
            for (i32 y = b.y0; y < b.y1; ++y)
                for (i32 x = b.x0; x < b.x1; ++x) {
                    const i32 q = id[at(x, y)];
                    if (q < 0) continue;
                    const f32 u = (static_cast<f32>(x) - bridge.x) / span;
                    ++reach[static_cast<usize>(q)][u < -0.3f ? 0 : u > 0.3f ? 1 : 2];
                }
            u32 best = 0;
            for (usize q = 0; q < area.size(); ++q) {
                const u32 least = std::min({reach[q][0], reach[q][1], reach[q][2]});
                if (static_cast<f32>(least) > 0.15f * span && area[q] > best) { best = area[q]; pick = static_cast<i32>(q); }
            }
            // Óculos de verdade cruzam a ponte de um lado ao outro num fio só e dão a
            // volta por BAIXO dos dois olhos. Ruga, olheira e sombra de pálpebra, não.
            if (pick >= 0) {
                const auto held = [&](i32 x, i32 y) { return x >= b.x0 && y >= b.y0 && x < b.x1 && y < b.y1 && id[at(x, y)] == pick; };
                u32 columns = 0, crossed = 0, deep = 0;
                for (i32 x = static_cast<i32>(bridge.x - 0.16f * span); x <= static_cast<i32>(bridge.x + 0.16f * span); ++x) {
                    u32 tall = 0;
                    for (i32 y = static_cast<i32>(bridge.y - 0.35f * span); y <= static_cast<i32>(bridge.y + 0.35f * span); ++y) tall += held(x, y);
                    ++columns;
                    crossed += tall > 0;
                    deep += static_cast<f32>(tall) > 0.16f * span;
                }
                f32 low = 1.0f;
                for (u32 e = 0; e < 2; ++e) {
                    const Vec2 c = e ? c1 : c0;
                    u32 all = 0, under = 0;
                    for (i32 x = static_cast<i32>(c.x - 0.6f * eyeE[e].x); x <= static_cast<i32>(c.x + 0.6f * eyeE[e].x); ++x) {
                        bool hit = false;
                        for (i32 y = static_cast<i32>(c.y + 0.6f * eyeE[e].y); y <= static_cast<i32>(c.y + 1.1f * span) && y < H; ++y)
                            hit = hit || (x >= 0 && x < W && y >= 0 && onFace(at(x, y)) && skinD(at(x, y)) > 5.0f && tint.distance(lab[at(x, y)]) < 12.0f);
                        ++all;
                        under += hit;
                    }
                    low = std::min(low, static_cast<f32>(under) / static_cast<f32>(std::max(all, 1u)));
                }
                u32 bulk = 0, size = 0;
                for (usize i = 0; i < n; ++i) if (id[i] == pick) { ++size; bulk += thick[i]; }
                const f32 solid = static_cast<f32>(bulk) / static_cast<f32>(std::max(size, 1u));
                if (std::getenv("AUREA_TRACE")) std::fprintf(stderr, "oculos: macico %.2f area %.2f tinta %.0f %.0f %.0f  ponte %.2f grossa %.2f embaixo %.2f\n", static_cast<f64>(solid), static_cast<f64>(size) / static_cast<f64>(span * span), static_cast<f64>(tint.c[0].l), static_cast<f64>(tint.c[0].a), static_cast<f64>(tint.c[0].b), static_cast<f64>(crossed) / std::max(columns, 1u), static_cast<f64>(deep) / std::max(columns, 1u), static_cast<f64>(low));
                // Armação é fio: quase nada dela é maciço, e cruza a ponte inteira. Branco do
                // olho, sombra e sulco de ruga são manchas.
                if (crossed * 20 < columns * 19 || solid > 0.15f || low < 0.4f) pick = -1;
            }
            if (pick >= 0) {
                out.glasses = true;
                std::vector<u8> sel(n, 0);
                for (usize i = 0; i < n; ++i) sel[i] = id[i] == pick && (m[i] || (off[i] && !thick[i]));
                morph(sel, w, h, std::max(1, px / 2), true);
                {
                    // Por cima do olho a armação encosta no escuro e no branco: segue a cor dela.
                    std::vector<usize> stack;
                    const auto frameLike = [&](usize i) {
                        const Lab& q = lab[i];
                        return off[i] && q.l > 45.0f && q.a > skin.c[0].a + 5.0f && tint.distance(q) < 22.0f && q.b > -6.0f;
                    };
                    for (usize i = 0; i < n; ++i) if (sel[i]) stack.push_back(i);
                    while (!stack.empty()) {
                        const usize i = stack.back();
                        stack.pop_back();
                        const i32 x = static_cast<i32>(i % w), y = static_cast<i32>(i / w);
                        for (i32 dy = -2; dy <= 2; ++dy)
                            for (i32 dx = -2; dx <= 2; ++dx) {
                                const i32 qx = x + dx, qy = y + dy;
                                if (qx < b.x0 || qy < b.y0 || qx >= b.x1 || qy >= b.y1) continue;
                                const usize t = at(qx, qy);
                                if (!sel[t] && frameLike(t)) { sel[t] = 1; stack.push_back(t); }
                            }
                    }
                }
                // O fio escuro que contorna a armação vai junto dela.
                std::vector<u8> rim = sel;
                morph(rim, w, h, std::max(1, px), true);
                for (usize i = 0; i < n; ++i) if (rim[i] && off[i] && lab[i].a > skin.c[0].a + 6.0f && tint.distance(lab[i]) < 34.0f) sel[i] = 1;
                for (usize i = 0; i < n; ++i) if (sel[i] && (onFace(i) || label[i] == kPartEars) && skinD(i) > 3.5f) label[i] = kPartGlasses;
            }
        }
    }
    std::vector<u8> eyeNs[2], eyeClosed[2];
    Box eyeBox[2]{};
    bool eyeGap[2]{};
    bool eyeDot[2] = {false, false};   // pupila em bolinha, solta no branco
    // Sombra de maquiagem acima dos cílios: colorida como a íris, mas é da pele.
    // Reta do topo da pálpebra (y = x * k + d); só existe quando há sombra.
    bool shaded[2]{};
    f32 lidK[2]{}, lidD[2]{};
    const auto over_lid = [&](u32 e, i32 x, i32 y) { return shaded[e] && y + 0.5f < lidK[e] * (x + 0.5f) + lidD[e]; };
    if (out.drawing) {
        f32 tint[2]{};
        for (u32 e = 0; e < 2; ++e) {
            const Vec2 c = centroid(eye[e]);
            f32 rx = 0.0f, ry = 0.0f;
            for (const Vec2& q : eye[e]) { rx = std::max(rx, std::fabs(q.x - c.x)); ry = std::max(ry, std::fabs(q.y - c.y)); }
            if (rx < 4.0f) continue;
            const Box b = box(c.x - 1.3f * rx, c.y - std::max(1.65f * ry, 1.2f * rx), c.x + 1.3f * rx, c.y + 1.3f * ry);
            const auto white = [&](i32 x, i32 y) { const Lab& q = lab[at(x, y)]; return onFace(at(x, y)) && q.l > 62.0f && std::hypot(q.a, q.b) < 16.0f && skinD(at(x, y)) > 9.0f; };
            // Em cada coluna com branco do olho, o topo do traço escuro logo acima dele.
            std::vector<Vec2> lid;
            for (i32 x = std::max(b.x0, static_cast<i32>(c.x - 1.1f * rx)); x < std::min(b.x1, static_cast<i32>(c.x + 1.1f * rx)); ++x) {
                i32 y = b.y1 - 1;
                while (y > b.y0 && !white(x, y)) --y;
                while (y > b.y0 && white(x, y)) --y;
                const i32 top = y;
                i32 ink = -1;
                for (; y > b.y0 && top - y < static_cast<i32>(0.4f * rx); --y) {
                    if (lab[at(x, y)].l < 30.0f) ink = y;
                    else if (ink >= 0) break;
                }
                if (ink >= 0) lid.push_back(Vec2{x + 0.5f, static_cast<f32>(ink)});
            }
            if (static_cast<f32>(lid.size()) < 0.35f * rx) continue;
            // Reta pela mediana das inclinações: um brilho solto não a entorta.
            std::vector<f32> ks, ds;
            for (usize k = 0; k < lid.size(); ++k)
                for (usize t = k + 1; t < lid.size(); ++t)
                    if (lid[t].x - lid[k].x > 0.4f * rx) ks.push_back((lid[t].y - lid[k].y) / (lid[t].x - lid[k].x));
            if (ks.empty()) continue;
            std::nth_element(ks.begin(), ks.begin() + static_cast<std::ptrdiff_t>(ks.size() / 2), ks.end());
            const f32 slope = clampf(ks[ks.size() / 2], -0.6f, 0.6f);
            for (const Vec2& q : lid) ds.push_back(q.y - slope * q.x);
            std::nth_element(ds.begin(), ds.begin() + static_cast<std::ptrdiff_t>(ds.size() / 2), ds.end());
            lidK[e] = slope;
            lidD[e] = ds[ds.size() / 2] - 0.04f * rx;
            u32 tinted = 0, above = 0, whole = 0;
            for (i32 y = b.y0; y < b.y1; ++y)
                for (i32 x = b.x0; x < b.x1; ++x) {
                    const usize i = at(x, y);
                    if (white(x, y)) { ++whole; above += y + 0.5f < lidK[e] * (x + 0.5f) + lidD[e]; }
                    tinted += onFace(i) && y + 0.5f < lidK[e] * (x + 0.5f) + lidD[e] - 0.1f * rx && lab[i].l > 32.0f && line[i] < 0.4f && skinD(i) > 14.0f && std::hypot(lab[i].a, lab[i].b) > 14.0f;
                }
            // Acima da pálpebra não há branco do olho: se há, a reta é a de baixo.
            tint[e] = above * 5 > whole ? 0.0f : static_cast<f32>(tinted) / (rx * rx);
        }
        if (std::getenv("AUREA_TRACE")) std::fprintf(stderr, "palpebra: %.2f %.2f  k %.2f %.2f\n", static_cast<f64>(tint[0]), static_cast<f64>(tint[1]), static_cast<f64>(lidK[0]), static_cast<f64>(lidK[1]));
        // Maquiagem vem nos dois olhos: num só, é íris que subiu demais.
        shaded[0] = shaded[1] = std::min(tint[0], tint[1]) > 0.25f;
    }
    for (u32 e = 0; e < 2; ++e) {
        const Vec2 c = centroid(eye[e]);
        f32 rx = 0.0f, ry = 0.0f;
        for (const Vec2& q : eye[e]) { rx = std::max(rx, std::fabs(q.x - c.x)); ry = std::max(ry, std::fabs(q.y - c.y)); }
        const u8 white = static_cast<u8>(kPartEyeWhiteL + e), irisRole = static_cast<u8>(kPartIrisL + e), lash = static_cast<u8>(kPartLashL + e);
        const Vec2 ic = face.at(iris_center(e));
        f32 ir = 0.0f;
        for (u32 k = 1; k < 5; ++k) { const Vec2 q = face.at(iris_center(e) + k); ir += 0.25f * std::hypot(q.x - ic.x, q.y - ic.y); }
        if (rx < 2.0f) continue;
        if (!out.drawing) {
            // Foto: a abertura é a dos pontos; a íris, um disco; os cílios, o escuro colado na pálpebra.
            const Box b = box(c.x - 1.5f * rx, c.y - 2.2f * ry - 0.2f * rx, c.x + 1.5f * rx, c.y + 1.6f * ry);
            f32 skinL = 0.0f, count = 0.0f;
            for (i32 y = b.y0; y < b.y1; ++y) for (i32 x = b.x0; x < b.x1; ++x) if (onFace(at(x, y)) && signed_distance(eye[e], x + 0.5f, y + 0.5f) > 0.3f * rx) { skinL += lab[at(x, y)].l; count += 1.0f; }
            skinL /= std::max(count, 1.0f);
            for (i32 y = b.y0; y < b.y1; ++y)
                for (i32 x = b.x0; x < b.x1; ++x) {
                    const usize i = at(x, y);
                    if (!onFace(i)) continue;
                    const f32 fx = x + 0.5f, fy = y + 0.5f, d = signed_distance(eye[e], fx, fy);
                    if (d <= 0.0f) label[i] = std::hypot(fx - ic.x, fy - ic.y) <= ir * 1.06f ? irisRole : white;
                    else if (d < 0.16f * rx && fy < c.y + 0.25f * ry && lab[i].l < skinL - 9.0f) label[i] = lash;
                }
            out.iris[e] = ic;
            out.irisR[e] = Vec2{ir * 1.06f, ir * 1.06f};
            out.irisFound[e] = ir > 1.0f;
            continue;
        }
        // Desenho: o que não é pele dentro da elipse do olho, ligado ao centro dela.
        const f32 ex0 = face.drawn ? 1.5f * rx : 2.0f * rx, up = face.drawn ? 1.65f * ry : std::max(2.8f * ry, 2.3f * rx),
                  down = face.drawn ? 1.3f * ry : std::max(2.5f * ry, 1.75f * rx);
        const Box b = box(c.x - ex0, c.y - up, c.x + ex0, c.y + down);
        const auto oval2 = [&](i32 x, i32 y, f32 k) {
            const f32 dy = y + 0.5f - c.y, ex = (x + 0.5f - c.x) / (ex0 * k), ey = dy / ((dy < 0.0f ? up : down) * k);
            return ex * ex + ey * ey <= 1.0f;
        };
        if (!hair.empty()) {
            f32 hairLow = 100.0f;
            for (const Lab& q : hair.c) hairLow = std::min(hairLow, q.l);
            // O canto do olho que a mecha levou: cor que não é de cabelo, ou um
            // pedaço solto dela cercado pelo olho.
            // O contorno da própria mecha (traço fino em pé, com cabelo de um lado) é dela.
            const i32 side = static_cast<i32>(std::lround(2.0f * pen + 2.0f));
            const auto edge = [&](i32 x, i32 y) {
                if (!stroke[at(x, y)]) return false;
                for (const auto& d : {std::array<i32, 2>{-side, 0}, {-side / 2, 0}, {side / 2, 0}, {side, 0}, {0, -side}, {-side / 2, -side}, {side / 2, -side}}) {
                    if (x + d[0] < 0 || x + d[0] >= W || y + d[1] < 0) continue;
                    const usize t = at(x + d[0], y + d[1]);
                    if (label[t] == kPartHairFront && !stroke[t] && hair.distance(lab[t]) < 9.0f) return true;
                }
                return false;
            };
            std::vector<u8> own(n, 0);
            for (i32 y = b.y0; y < b.y1; ++y) for (i32 x = b.x0; x < b.x1; ++x) own[at(x, y)] = (label[at(x, y)] == kPartHairFront || onFace(at(x, y))) && edge(x, y);
            for (usize i = 0; i < n; ++i) if (own[i]) label[i] = kPartHairFront;
            for (i32 y = b.y0; y < b.y1; ++y)
                for (i32 x = b.x0; x < b.x1; ++x) {
                    const usize i = at(x, y);
                    if (label[i] == kPartHairFront && !own[i] && oval2(x, y, 0.9f) && (hair.distance(lab[i]) > 11.0f || (hairLow > 35.0f && lab[i].l < hairLow - 12.0f))) label[i] = kPartFace;
                }
            std::vector<u8> m(n, 0);
            for (usize i = 0; i < n; ++i) m[i] = label[i] == kPartHairFront;
            std::vector<i32> hid;
            std::vector<u32> harea;
            components(m, w, h, hid, harea);
            for (i32 y = b.y0; y < b.y1; ++y)
                for (i32 x = b.x0; x < b.x1; ++x) {
                    const i32 q = hid[at(x, y)];
                    if (q >= 0 && oval2(x, y, 0.9f) && static_cast<f32>(harea[static_cast<usize>(q)]) < 0.25f * rx * rx) label[at(x, y)] = kPartFace;
                }
        }
        std::vector<u8> ns(n, 0);
        for (i32 y = b.y0; y < b.y1; ++y)
            for (i32 x = b.x0; x < b.x1; ++x) {
                const usize i = at(x, y);
                ns[i] = oval2(x, y, 1.0f) && (label[i] == kPartGlasses || (onFace(i) && (skinD(i) > 9.0f || line[i] > 0.5f)));
            }
        if (shaded[e]) for (i32 y = b.y0; y < b.y1; ++y) for (i32 x = b.x0; x < b.x1; ++x) if (over_lid(e, x, y)) ns[at(x, y)] = 0;
        std::vector<i32> id;
        std::vector<u32> area;
        components(ns, w, h, id, area);
        std::vector<u8> keep(area.size(), 0);
        for (i32 y = b.y0; y < b.y1; ++y) for (i32 x = b.x0; x < b.x1; ++x) if (id[at(x, y)] >= 0 && label[at(x, y)] != kPartGlasses && (oval2(x, y, 0.55f) || (y + 0.5f < c.y && oval2(x, y, 0.92f) && lab[at(x, y)].l < 30.0f))) keep[static_cast<usize>(id[at(x, y)])] = 1;
        for (usize i = 0; i < n; ++i) if (ns[i] && !keep[static_cast<usize>(id[i])]) ns[i] = 0;
        // O branco: pele-clara cercada pelo traço (com folga para traço interrompido).
        std::vector<u8> wall = ns, open(n, 0);
        const i32 gap = std::max(1, static_cast<i32>(std::lround(0.10f * rx)));
        morph(wall, w, h, gap, true);
        std::vector<usize> stack;
        for (i32 y = b.y0; y < b.y1; ++y)
            for (i32 x = b.x0; x < b.x1; ++x) {
                const usize i = at(x, y);
                if (!wall[i] && (!oval2(x, y, 0.97f) || x == b.x0 || y == b.y0 || x == b.x1 - 1 || y == b.y1 - 1)) { open[i] = 1; stack.push_back(i); }
            }
        while (!stack.empty()) {
            const usize i = stack.back();
            stack.pop_back();
            const i32 x = static_cast<i32>(i % w), y = static_cast<i32>(i / w);
            const i32 nb[4][2] = {{x - 1, y}, {x + 1, y}, {x, y - 1}, {x, y + 1}};
            for (const auto& q : nb) {
                if (q[0] < b.x0 || q[1] < b.y0 || q[0] >= b.x1 || q[1] >= b.y1) continue;
                const usize t = at(q[0], q[1]);
                if (!open[t] && !wall[t]) { open[t] = 1; stack.push_back(t); }
            }
        }
        std::vector<u8> closed(n, 0);
        for (i32 y = b.y0; y < b.y1; ++y) for (i32 x = b.x0; x < b.x1; ++x) closed[at(x, y)] = !open[at(x, y)] && oval2(x, y, 1.0f);
        morph(closed, w, h, gap, false);
        // Íris: o colorido ou escuro do meio, abaixo dos cílios. O colorido que só tem
        // branco do olho por cima é a sombra embaixo da pálpebra, não a íris.
        std::vector<f32> xs, ys;
        std::vector<i32> whiteTop(static_cast<usize>(b.x1 - b.x0), H), whiteLow(static_cast<usize>(b.x1 - b.x0), -1);
        for (i32 x = b.x0; x < b.x1; ++x) {
            i32 run = 0;
            for (i32 y = b.y0; y < b.y1; ++y) {
                const usize i = at(x, y);
                const bool pale = onFace(i) && lab[i].l > 68.0f && std::hypot(lab[i].a, lab[i].b) < 18.0f && skinD(i) > 9.0f;
                run = pale ? run + 1 : 0;
                if (run < std::max(2, static_cast<i32>(0.06f * rx))) continue;
                i32& t = whiteTop[static_cast<usize>(x - b.x0)];
                t = std::min(t, y);
                whiteLow[static_cast<usize>(x - b.x0)] = y;
            }
        }
        for (i32 y = b.y0; y < b.y1; ++y)
            for (i32 x = b.x0; x < b.x1; ++x) {
                const usize i = at(x, y);
                if (!ns[i] || label[i] == kPartGlasses || std::fabs(x + 0.5f - c.x) > 0.75f * rx) continue;
                if (taught && parts->at(x + 0.5f, y + 0.5f)[kAnimeEyes] < 0.25f && parts->at(x + 0.5f, y + 0.5f)[kAnimeFace] > 0.6f) continue;   // sombra da pele
                if (y > whiteLow[static_cast<usize>(x - b.x0)] && whiteTop[static_cast<usize>(x - b.x0)] < H) continue;
                const f32 chroma = std::hypot(lab[i].a, lab[i].b);
                if (lab[i].l > 24.0f && chroma > 14.0f && skinD(i) > 14.0f) { xs.push_back(x + 0.5f); ys.push_back(y + 0.5f); }
            }
        const auto pct = [](std::vector<f32>& v, f32 q) {
            const auto k = v.begin() + static_cast<std::ptrdiff_t>(q * static_cast<f32>(v.size() - 1));
            std::nth_element(v.begin(), k, v.end());
            return *k;
        };
        Vec2 ic2 = ic, ir2{ir * 1.1f, ir * 1.25f};
        bool gapAbove = false;
        if (static_cast<f32>(xs.size()) > 0.12f * rx * rx) {
            const f32 x0 = pct(xs, 0.04f), x1 = pct(xs, 0.96f), y0 = pct(ys, 0.04f), y1 = pct(ys, 0.97f);
            ic2 = Vec2{0.5f * (x0 + x1), 0.5f * (y0 + y1)};
            ir2 = Vec2{0.5f * (x1 - x0) * 1.12f + 0.5f, 0.5f * (y1 - y0) * 1.12f + 0.5f};
            {
                // A largura: nas linhas do meio, do centro para fora até o branco ou a pele.
                const auto irisLike = [&](i32 x, i32 y) {
                    const usize i = at(x, y);
                    if (label[i] == kPartGlasses) return 0;
                    if (!onFace(i)) return -1;
                    const f32 chroma = std::hypot(lab[i].a, lab[i].b);
                    return skinD(i) > 9.0f && !(lab[i].l > 68.0f && chroma < 18.0f) ? 1 : -1;
                };
                std::vector<f32> left, right;
                const i32 reach = static_cast<i32>(1.3f * rx), hole = std::max(2, static_cast<i32>(0.22f * rx));
                for (i32 y = static_cast<i32>(ic2.y - 0.1f * ir2.y); y <= static_cast<i32>(ic2.y + 0.5f * ir2.y); ++y) {
                    if (y < b.y0 || y >= b.y1) continue;
                    i32 edge[2] = {-1, -1};
                    for (u32 side = 0; side < 2; ++side) {
                        const i32 dir = side ? 1 : -1;
                        i32 x = static_cast<i32>(ic2.x), miss = 0;
                        for (i32 k = 0; k < reach && x >= b.x0 && x < b.x1; ++k, x += dir) {
                            const i32 v = irisLike(x, y);
                            if (v > 0) { edge[side] = x; miss = 0; } else if (v < 0 && ++miss > hole) break;
                        }
                    }
                    if (edge[0] >= 0 && edge[1] >= 0) { left.push_back(static_cast<f32>(edge[0])); right.push_back(static_cast<f32>(edge[1] + 1)); }
                }
                if (left.size() > 3) {
                    const f32 l0 = pct(left, 0.35f), r0 = pct(right, 0.65f);
                    if (r0 - l0 > 0.5f * rx) { ic2.x = 0.5f * (l0 + r0); ir2.x = 0.5f * (r0 - l0) + 0.5f; ir2.y = std::max(ir2.y, ir2.x); }
                }
            }
            // A altura: linha a linha, enquanto o miolo não for pele nem branco (o topo
            // escuro e a base clara da íris também são dela).
            const f32 skinChroma = std::hypot(skin.c[0].a, skin.c[0].b);
            const auto filled = [&](i32 y) {
                u32 in = 0, all = 0;
                for (i32 x = static_cast<i32>(ic2.x - 0.75f * ir2.x); x <= static_cast<i32>(ic2.x + 0.75f * ir2.x); ++x) {
                    if (x < 0 || x >= W || y < 0 || y >= H) continue;
                    const Lab& q = lab[at(x, y)];
                    ++all;
                    if (over_lid(e, x, y)) continue;
                    in += label[at(x, y)] == kPartGlasses || (skin.distance(q) > 5.0f && !(q.l > 82.0f && std::hypot(q.a, q.b) < 0.6f * skinChroma));
                }
                return all && in * 5 > all * 2;
            };
            i32 lo = static_cast<i32>(ic2.y), hi = lo;
            const i32 reach = static_cast<i32>(1.9f * ir2.x);
            while (lo - 1 > static_cast<i32>(ic2.y) - reach && filled(lo - 1)) --lo;
            // A base clara (brilho) some na pele: um vão curto não acaba a íris.
            const i32 gapRows = std::max(2, static_cast<i32>(0.5f * ir2.x));
            for (i32 y = hi + 1, miss = 0; y < static_cast<i32>(ic2.y) + reach && miss <= gapRows; ++y) {
                if (filled(y)) { hi = y; miss = 0; } else ++miss;
            }
            gapAbove = lo - 1 > static_cast<i32>(ic2.y) - reach;
            const f32 bottom = static_cast<f32>(hi) + 1.0f;
            // Sem vão entre a íris e os cílios: a proporção comum do desenho (o topo fica atrás deles).
            const f32 half = clampf(0.5f * (bottom - static_cast<f32>(lo)), 0.95f * ir2.x, (gapAbove ? 1.6f : 1.2f) * ir2.x);
            ir2.y = half;
            ic2.y = bottom - half;
        }
        if (static_cast<f32>(xs.size()) <= 0.12f * rx * rx) {
            // Pupila só de tinta, pendurada nos cílios: é onde o preto desce bem mais
            // do que no resto da linha.
            const i32 x0 = std::max(b.x0, static_cast<i32>(c.x - 0.95f * rx)), x1 = std::min(b.x1, static_cast<i32>(c.x + 0.95f * rx));
            std::vector<f32> run, some;
            std::vector<i32> end;
            for (i32 x = x0; x < x1; ++x) {
                i32 best = 0, at0 = -1, cur = 0;
                for (i32 y = b.y0; y < b.y1; ++y) {
                    const usize i = at(x, y);
                    cur = ns[i] && lab[i].l < 28.0f ? cur + 1 : 0;
                    if (cur > best) { best = cur; at0 = y + 1; }
                }
                run.push_back(static_cast<f32>(best));
                end.push_back(at0);
                if (best > 1) some.push_back(static_cast<f32>(best));
            }
            // Pupila solta no branco (bolinha, oval): a mancha preta inteira do meio do olho.
            bool dot = false;
            {
                std::vector<u8> m(n, 0);
                for (i32 y = b.y0; y < b.y1; ++y) for (i32 x = b.x0; x < b.x1; ++x) m[at(x, y)] = oval2(x, y, 1.0f) && onFace(at(x, y)) && lab[at(x, y)].l < 30.0f;
                std::vector<i32> did;
                std::vector<u32> darea;
                components(m, w, h, did, darea);
                std::vector<std::array<i32, 4>> q(darea.size(), std::array<i32, 4>{W, H, 0, 0});
                for (i32 y = b.y0; y < b.y1; ++y)
                    for (i32 x = b.x0; x < b.x1; ++x)
                        if (const i32 k = did[at(x, y)]; k >= 0) { auto& t = q[static_cast<usize>(k)]; t[0] = std::min(t[0], x); t[1] = std::min(t[1], y); t[2] = std::max(t[2], x + 1); t[3] = std::max(t[3], y + 1); }
                u32 best = 0;
                for (usize k = 0; k < q.size(); ++k) {
                    const f32 dw = static_cast<f32>(q[k][2] - q[k][0]), dh = static_cast<f32>(q[k][3] - q[k][1]), full = static_cast<f32>(darea[k]) / std::max(dw * dh, 1.0f);
                    if (dw < 0.18f * rx || dh < 0.18f * rx || dw > 2.0f * dh || dh > 3.0f * dw || full < 0.66f || darea[k] <= best) continue;
                    if (std::fabs(0.5f * static_cast<f32>(q[k][0] + q[k][2]) - c.x) > 0.9f * rx) continue;
                    best = darea[k];
                    dot = true;
                    ic2 = Vec2{0.5f * static_cast<f32>(q[k][0] + q[k][2]), 0.5f * static_cast<f32>(q[k][1] + q[k][3])};
                    ir2 = Vec2{0.5f * dw + 1.0f, 0.5f * dh + 1.0f};
                }
                eyeDot[e] = dot;
            }
            if (!dot && some.size() > 6) {
                const f32 usual = pct(some, 0.4f), least = std::max(1.7f * usual, usual + 0.12f * rx);
                i32 from = -1, bestFrom = -1, bestLen = 0, low = 0, bestLow = 0;
                for (i32 k = 0; k <= static_cast<i32>(run.size()); ++k) {
                    if (k < static_cast<i32>(run.size()) && run[static_cast<usize>(k)] >= least) {
                        if (from < 0) { from = k; low = 0; }
                        low = std::max(low, end[static_cast<usize>(k)]);
                    } else if (from >= 0) {
                        if (k - from > bestLen) { bestLen = k - from; bestFrom = from; bestLow = low; }
                        from = -1;
                    }
                }
                if (static_cast<f32>(bestLen) > 0.18f * rx && static_cast<f32>(bestLen) < 1.3f * rx) {
                    const f32 half = 0.5f * static_cast<f32>(bestLen) + 1.0f;
                    ic2 = Vec2{static_cast<f32>(x0 + bestFrom) + 0.5f * static_cast<f32>(bestLen), static_cast<f32>(bestLow) - half + 0.5f};
                    ir2 = Vec2{half, half};
                }
            }
        }
        out.iris[e] = ic2;
        out.irisR[e] = ir2;
        out.irisFound[e] = true;
        eyeNs[e] = std::move(ns);
        eyeClosed[e] = std::move(closed);
        eyeBox[e] = b;
        eyeGap[e] = gapAbove;
    }
    if (out.drawing && out.irisFound[0] && out.irisFound[1] && std::fabs(face.yaw) < 25.0f) {
        // Os dois olhos são do mesmo desenho: o que um lado mediu de menos, o outro completa.
        f32 low[2], half = 0.0f;
        for (u32 e = 0; e < 2; ++e) { low[e] = out.iris[e].y + out.irisR[e].y - eyeC[e].y; half = std::max(half, out.irisR[e].y); }
        const f32 base = std::max(low[0], low[1]);
        for (u32 e = 0; e < 2; ++e) {
            const f32 bottom = eyeC[e].y + std::min(base, low[e] + 0.4f * half);
            out.irisR[e].y = std::min(half, 1.35f * out.irisR[e].y);
            out.iris[e].y = bottom - out.irisR[e].y;
        }
        eyeGap[0] = eyeGap[1] = eyeGap[0] || eyeGap[1];
    }
    for (u32 e = 0; e < 2 && out.drawing; ++e) {
        if (!out.irisFound[e]) continue;
        const u8 white = static_cast<u8>(kPartEyeWhiteL + e), irisRole = static_cast<u8>(kPartIrisL + e), lash = static_cast<u8>(kPartLashL + e);
        const std::vector<u8>&ns = eyeNs[e], &closed = eyeClosed[e];
        const Box b = eyeBox[e];
        {
            // A base da íris de desenho costuma ser clara, quase pele: vale o último
            // traço dela nas colunas do meio.
            std::vector<f32> low;
            const Vec2 c0 = out.iris[e], r0 = out.irisR[e];
            const i32 hole = std::max(2, static_cast<i32>(0.5f * r0.x));
            for (i32 x = static_cast<i32>(c0.x - 0.5f * r0.x); x <= static_cast<i32>(c0.x + 0.5f * r0.x); ++x) {
                i32 last = -1, miss = 0;
                for (i32 y = static_cast<i32>(c0.y + 0.3f * r0.y); y < std::min(b.y1, static_cast<i32>(c0.y + 1.5f * r0.y)) && miss <= hole; ++y) {
                    if (x < b.x0 || x >= b.x1 || y < b.y0) break;
                    const usize i = at(x, y);
                    if (label[i] == kPartGlasses || skinD(i) > 5.5f || line[i] > 0.3f) { last = y; miss = 0; } else ++miss;
                }
                const f32 u = (x + 0.5f - c0.x) / r0.x;
                if (last >= 0) low.push_back((static_cast<f32>(last) + 1.0f - c0.y) / std::sqrt(1.0f - u * u));
            }
            if (low.size() > 3) {
                std::nth_element(low.begin(), low.begin() + static_cast<std::ptrdiff_t>(low.size() / 2), low.end());
                const f32 d = clampf(low[low.size() / 2], 0.85f * r0.y, 1.4f * r0.y), top = c0.y - r0.y;
                out.irisR[e].y = 0.5f * (c0.y + d - top);
                out.iris[e].y = top + out.irisR[e].y;
            }
        }
        const Vec2 ic2 = out.iris[e], ir2 = out.irisR[e];
        f32 rx2 = 0.0f;
        for (const Vec2& q : eye[e]) rx2 = std::max(rx2, std::fabs(q.x - centroid(eye[e]).x));
        Lab tone{50.0f, 0.0f, 0.0f};
        {
            std::vector<Lab> m;
            for (i32 y = b.y0; y < b.y1; ++y)
                for (i32 x = b.x0; x < b.x1; ++x) {
                    const f32 ex = (x + 0.5f - ic2.x) / ir2.x, ey = (y + 0.5f - ic2.y) / ir2.y;
                    if (ex * ex + ey * ey < 0.6f && ey > -0.3f && label[at(x, y)] != kPartGlasses && lab[at(x, y)].l > 22.0f && lab[at(x, y)].l < 75.0f) m.push_back(lab[at(x, y)]);
                }
            if (m.size() > 12) {
                tone = Lab{};
                for (const Lab& q : m) { tone.l += q.l; tone.a += q.a; tone.b += q.b; }
                const f32 k = 1.0f / static_cast<f32>(m.size());
                tone = Lab{tone.l * k, tone.a * k, tone.b * k};
            }
        }
        const auto disc = [&](i32 x, i32 y) { const f32 ex = (x + 0.5f - ic2.x) / ir2.x, ey = (y + 0.5f - ic2.y) / ir2.y; return ex * ex + ey * ey <= 1.0f; };
        const auto reach2 = [&](i32 x, i32 y) { const f32 ex = (x + 0.5f - ic2.x) / (1.9f * ir2.x), ey = (y + 0.5f - ic2.y) / (1.7f * ir2.y); return ex * ex + ey * ey <= 1.0f; };
        // A faixa dos cílios em cada coluna: o primeiro traço escuro de cima para baixo.
        std::vector<i32> bandTop(static_cast<usize>(b.x1 - b.x0), -1), bandEnd(static_cast<usize>(b.x1 - b.x0), -1);
        {
            const i32 limit = static_cast<i32>(ic2.y - 0.1f * ir2.y);
            // Todos os trechos escuros da coluna; a ponta de uma mecha ou a dobra da
            // pálpebra vêm antes dos cílios, mas são mais finas do que eles.
            std::vector<std::vector<std::array<i32, 2>>> runs(static_cast<usize>(b.x1 - b.x0));
            std::vector<i32> outer;
            for (i32 x = b.x0; x < b.x1; ++x) {
                auto& list = runs[static_cast<usize>(x - b.x0)];
                i32 miss = 0, top = -1, end = -1, longest = 0;
                const auto close = [&] { if (top >= 0 && end - top >= std::max(1, px)) { list.push_back({top, end}); longest = std::max(longest, end - top + 1); } top = -1; };
                for (i32 y = b.y0; y < std::min(b.y1, limit); ++y) {
                    const usize i = at(x, y);
                    const bool ink = ns[i] && label[i] != kPartGlasses && (lab[i].l < 21.0f || (lab[i].l < 45.0f && std::hypot(lab[i].a - tone.a, lab[i].b - tone.b) > 22.0f));
                    if (ink) { if (top < 0) top = y; end = y; miss = 0; }
                    else if (top >= 0 && ++miss > px) close();
                }
                close();
                const f32 u = std::fabs(x + 0.5f - ic2.x) / ir2.x;
                if (longest && u > 0.75f && u < 1.9f) outer.push_back(longest);
            }
            i32 usual = 0;
            if (outer.size() > 4) { std::nth_element(outer.begin(), outer.begin() + static_cast<std::ptrdiff_t>(outer.size() / 2), outer.end()); usual = outer[outer.size() / 2]; }
            for (usize k = 0; k < runs.size(); ++k) {
                if (runs[k].empty()) continue;
                usize pick = 0;
                if (usual) while (pick + 1 < runs[k].size() && (runs[k][pick][1] - runs[k][pick][0] + 1) * 20 < usual * 11) ++pick;
                if (usual && (runs[k][pick][1] - runs[k][pick][0] + 1) * 20 < usual * 11) pick = 0;
                bandTop[k] = runs[k][pick][0];
                // Pupila preta colada nos cílios: a faixa para na espessura deles.
                bandEnd[k] = usual ? std::min(runs[k][pick][1], bandTop[k] + std::max(usual * 8 / 5, usual + px)) : runs[k][pick][1];
            }
            if (usual) {
                // Onde a pupila preta pende dos cílios, a borda de baixo deles é a curva que
                // as colunas de fora da íris desenham.
                f64 m[3][4] = {};
                u32 count[2] = {};
                for (usize k = 0; k < runs.size(); ++k) {
                    if (bandEnd[k] < 0) continue;
                    const f64 u = (static_cast<f64>(b.x0) + static_cast<f64>(k) + 0.5 - ic2.x) / ir2.x;
                    if (std::fabs(u) < 1.1 || std::fabs(u) > 2.6) continue;
                    const f64 v = bandEnd[k], p[3] = {1.0, u, u * u};
                    for (u32 r = 0; r < 3; ++r) { for (u32 t = 0; t < 3; ++t) m[r][t] += p[r] * p[t]; m[r][3] += p[r] * v; }
                    ++count[u > 0.0];
                }
                if (static_cast<f32>(std::min(count[0], count[1])) > 0.25f * ir2.x) {
                    m[2][2] += 0.15 * (count[0] + count[1]);
                    for (u32 r = 0; r < 3; ++r)
                        for (u32 t = r + 1; t < 3; ++t) { const f64 q = m[t][r] / m[r][r]; for (u32 j = r; j < 4; ++j) m[t][j] -= q * m[r][j]; }
                    const f64 q2 = m[2][3] / m[2][2], q1 = (m[1][3] - m[1][2] * q2) / m[1][1], q0 = (m[0][3] - m[0][1] * q1 - m[0][2] * q2) / m[0][0];
                    for (usize k = 0; k < runs.size(); ++k) {
                        const f64 u = (static_cast<f64>(b.x0) + static_cast<f64>(k) + 0.5 - ic2.x) / ir2.x;
                        if (bandEnd[k] < 0 || std::fabs(u) > 1.1 || (bandEnd[k] - bandTop[k] + 1) * 10 < usual * 13) continue;
                        bandEnd[k] = std::min(bandEnd[k], std::max(static_cast<i32>(std::lround(q0 + q1 * u + q2 * u * u)), bandTop[k] + std::max(usual / 2, 1)));
                    }
                }
            }
            // Um fio de cabelo corta a faixa: vale a das colunas vizinhas.
            const i32 wide = std::max(2, static_cast<i32>(0.18f * ir2.x));
            const std::vector<i32> t0 = bandTop, e0 = bandEnd;
            for (i32 k = 0; k < b.x1 - b.x0; ++k) {
                std::vector<i32> a, z;
                for (i32 d = -wide; d <= wide; ++d) if (k + d >= 0 && k + d < b.x1 - b.x0 && e0[static_cast<usize>(k + d)] >= 0) { a.push_back(t0[static_cast<usize>(k + d)]); z.push_back(e0[static_cast<usize>(k + d)]); }
                if (static_cast<i32>(a.size()) < wide) continue;
                std::sort(a.begin(), a.end());
                std::sort(z.begin(), z.end());
                bandTop[static_cast<usize>(k)] = a[a.size() / 2];
                bandEnd[static_cast<usize>(k)] = z[z.size() / 2];
            }
        }
        for (i32 y = b.y0; y < b.y1; ++y)
            for (i32 x = b.x0; x < b.x1; ++x) {
                const usize i = at(x, y);
                const bool dark = lab[i].l < 45.0f, in = disc(x, y);
                if (!onFace(i) || (!in && !ns[i] && !closed[i]) || over_lid(e, x, y)) continue;
                const f32 fy = y + 0.5f, chroma = std::hypot(lab[i].a, lab[i].b);
                const bool pale = (chroma < 9.0f && lab[i].l > 70.0f) || (chroma < 18.0f && lab[i].l > 68.0f && skinD(i) > 9.0f);
                const usize k = static_cast<usize>(x - b.x0);
                if (std::fabs(x + 0.5f - ic2.x) < ir2.x && bandEnd[k] >= 0) {
                    // Na coluna da íris: até o fim da faixa é cílio; dali para baixo é olho.
                    if (y <= bandEnd[k]) {
                        if (y >= bandTop[k] - 2 * px) label[i] = lash;
                        else if (ns[i] && dark) label[i] = lash;
                        continue;
                    }
                    if (in || (ns[i] && !pale && fy < ic2.y)) { label[i] = irisRole; continue; }
                    if (fy < ic2.y) { if (pale || closed[i]) label[i] = white; continue; }
                }
                if (ns[i] && dark && !in && fy < ic2.y) label[i] = lash;
                else if (in) label[i] = irisRole;
                else if (ns[i] && fy < ic2.y + 0.35f * ir2.y && !pale && (line[i] > 0.35f || lab[i].l < 62.0f || skinD(i) > 16.0f)) label[i] = lash;
                else if (closed[i] && fy < ic2.y + 1.15f * ir2.y && fy > ic2.y - 1.15f * ir2.y && lab[i].l > 60.0f && (pale || chroma < 0.9f * std::hypot(skin.c[0].a, skin.c[0].b))) label[i] = white;
            }
        // Branco que encosta na pele sem traço: mais claro e mais neutro que ela.
        const f32 skinC = std::hypot(skin.c[0].a, skin.c[0].b);
        for (i32 y = b.y0; y < b.y1; ++y)
            for (i32 x = b.x0; x < b.x1; ++x) {
                const usize i = at(x, y);
                const f32 u = (x + 0.5f - ic2.x) / (2.1f * ir2.x), t = (y + 0.5f - ic2.y) / (1.1f * ir2.y);
                if (onFace(i) && u * u + t * t <= 1.0f && lab[i].l > 82.0f && std::hypot(lab[i].a, lab[i].b) < 0.6f * skinC) label[i] = white;
            }
        {
            // A tinta dos cílios é uma só: o que sobrou dela no rosto ficaria parado ao piscar.
            std::vector<usize> flow;
            for (i32 y = b.y0; y < b.y1; ++y) for (i32 x = b.x0; x < b.x1; ++x) if (label[at(x, y)] == lash && lab[at(x, y)].l < 35.0f) flow.push_back(at(x, y));
            for (usize head = 0; head < flow.size(); ++head) {
                const usize i = flow[head];
                const i32 x = static_cast<i32>(i % w), y = static_cast<i32>(i / w);
                for (const auto& d : {std::array<i32, 2>{0, -1}, {0, 1}, {-1, 0}, {1, 0}}) {
                    const i32 nx = x + d[0], ny = y + d[1];
                    if (nx < b.x0 || ny < b.y0 || nx >= b.x1 || ny >= b.y1) continue;
                    const usize t = at(nx, ny);
                    if (!onFace(t) || over_lid(e, nx, ny) || static_cast<f32>(ny) > ic2.y || lab[t].l > 38.0f || dist(lab[t], lab[i]) > 9.0f) continue;
                    label[t] = lash;
                    flow.push_back(t);
                }
            }
        }
        {
            // O branco vai até o traço: num olho semicerrado ele desce bem mais que a íris.
            std::vector<usize> flow;
            for (i32 y = b.y0; y < b.y1; ++y) for (i32 x = b.x0; x < b.x1; ++x) if (label[at(x, y)] == white && line[at(x, y)] < 0.3f) flow.push_back(at(x, y));
            for (usize head = 0; head < flow.size(); ++head) {
                const usize i = flow[head];
                const i32 x = static_cast<i32>(i % w), y = static_cast<i32>(i / w);
                for (const auto& d : {std::array<i32, 2>{0, -1}, {0, 1}, {-1, 0}, {1, 0}}) {
                    const i32 nx = x + d[0], ny = y + d[1];
                    if (nx < b.x0 || ny < b.y0 || nx >= b.x1 || ny >= b.y1) continue;
                    const usize t = at(nx, ny);
                    if (!onFace(t) || over_lid(e, nx, ny) || line[t] > 0.5f || dist(lab[t], lab[i]) > 5.5f) continue;
                    if (!(lab[t].l > 60.0f && skinD(t) > 9.0f && std::hypot(lab[t].a, lab[t].b) < 18.0f)) continue;
                    label[t] = white;
                    flow.push_back(t);
                }
            }
        }
        if (!hair.empty()) {
            // Cabelo branco ao lado do olho: a mecha continua sendo mecha enquanto a cor
            // dela seguir sem traço no meio (o branco do olho é um tom abaixo).
            std::vector<usize> flow;
            for (i32 y = b.y0; y < b.y1; ++y) for (i32 x = b.x0; x < b.x1; ++x) if (const usize i = at(x, y); label[i] == kPartHairFront && lab[i].l > 88.0f) flow.push_back(i);
            for (usize head = 0; head < flow.size(); ++head) {
                const usize i = flow[head];
                const i32 x = static_cast<i32>(i % w), y = static_cast<i32>(i / w);
                for (const auto& d : {std::array<i32, 2>{0, -1}, {0, 1}, {-1, 0}, {1, 0}}) {
                    const i32 nx = x + d[0], ny = y + d[1];
                    if (nx < b.x0 || ny < b.y0 || nx >= b.x1 || ny >= b.y1) continue;
                    const usize t = at(nx, ny);
                    if (label[t] != white || line[t] > 0.3f || hair.distance(lab[t]) > 6.0f || dist(lab[t], lab[i]) > 2.5f) continue;
                    label[t] = kPartHairFront;
                    flow.push_back(t);
                }
            }
            // Fio de cabelo que cruza os cílios: é da franja, não pisca.
            f32 hairL = 0.0f;
            for (const Lab& q : hair.c) hairL = std::max(hairL, q.l);
            if (hairL > 45.0f) {
                std::vector<u8> strand(n, 0);
                for (i32 y = b.y0; y < b.y1; ++y)
                    for (i32 x = b.x0; x < b.x1; ++x) {
                        const usize i = at(x, y);
                        strand[i] = label[i] == kPartHairFront || (label[i] == lash && lab[i].l > 34.0f && hair.distance(lab[i]) < 14.0f && hair.distance(lab[i]) < skinD(i));
                    }
                std::vector<i32> sid;
                std::vector<u32> sarea;
                components(strand, w, h, sid, sarea);
                std::vector<u8> held(sarea.size(), 0);
                for (i32 y = b.y0; y < b.y1; ++y) for (i32 x = b.x0; x < b.x1; ++x) if (sid[at(x, y)] >= 0 && label[at(x, y)] == kPartHairFront) held[static_cast<usize>(sid[at(x, y)])] = 1;
                for (i32 y = b.y0; y < b.y1; ++y) for (i32 x = b.x0; x < b.x1; ++x) { const usize i = at(x, y); if (label[i] == lash && strand[i] && held[static_cast<usize>(sid[i])]) label[i] = kPartHairFront; }
            }
        }
        if (eyeDot[e]) {
            // A bolinha é uma peça só: a metade de cima dela não é cílio.
            for (i32 y = b.y0; y < b.y1; ++y)
                for (i32 x = b.x0; x < b.x1; ++x) {
                    const f32 ex = (x + 0.5f - ic2.x) / (ir2.x + 1.0f), ey = (y + 0.5f - ic2.y) / (ir2.y + 1.0f);
                    if (const usize i = at(x, y); ex * ex + ey * ey <= 1.0f && label[i] == lash) label[i] = irisRole;
                }
        }
        {
            // O branco chapado que vai além da elipse da busca: a mesma cor lisa, até o traço.
            // Só quando a pele do desenho não é branca também.
            Lab tint{};
            f32 count = 0.0f;
            std::vector<usize> flow, grown;
            std::vector<u8> seen(n, 0);
            for (i32 y = b.y0; y < b.y1; ++y)
                for (i32 x = b.x0; x < b.x1; ++x)
                    if (const usize i = at(x, y); label[i] == white && line[i] < 0.3f && lab[i].l > 72.0f) {
                        flow.push_back(i);
                        seen[i] = 1;
                        tint.l += lab[i].l; tint.a += lab[i].a; tint.b += lab[i].b;
                        count += 1.0f;
                    }
            if (count > 0.05f * ir2.x * ir2.y) {
                tint = Lab{tint.l / count, tint.a / count, tint.b / count};
                // O branco tem sombra de um lado: vale a faixa toda, bem antes de chegar na pele.
                const f32 away = dist(tint, skin.c[0]), reach3 = clampf(0.6f * away, 6.0f, 13.0f);
                bool spilled = away < 14.0f;
                const f32 wide = 3.0f * std::max(ir2.x, rx2);
                for (usize head = 0; head < flow.size() && !spilled; ++head) {
                    const usize i = flow[head];
                    const i32 x = static_cast<i32>(i % w), y = static_cast<i32>(i / w);
                    for (const auto& d : {std::array<i32, 2>{0, -1}, {0, 1}, {-1, 0}, {1, 0}}) {
                        const i32 nx = x + d[0], ny = y + d[1];
                        if (nx < 0 || ny < 0 || nx >= W || ny >= H) continue;
                        const usize t = at(nx, ny);
                        if (seen[t] || !onFace(t) || over_lid(e, nx, ny) || line[t] > 0.5f || dist(lab[t], tint) > reach3) continue;
                        seen[t] = 1;
                        flow.push_back(t);
                        if (label[t] == white) continue;
                        grown.push_back(t);
                        spilled = std::fabs(nx - ic2.x) > wide || std::fabs(ny - ic2.y) > wide;
                    }
                }
                if (!spilled && static_cast<f32>(grown.size()) < 3.0f * count) for (const usize t : grown) label[t] = white;
            }
        }
        if (taught) {
            // O branco inteiro do olho, pela rede: num desenho chapado ele é um bloco que vai
            // bem além da elipse, e o resto ficava no rosto (não piscava com o olho).
            const Vec2 other = eyeC[1 - e];
            for (i32 y = b.y0; y < b.y1; ++y)
                for (i32 x = b.x0; x < b.x1; ++x) {
                    const usize i = at(x, y);
                    if (label[i] != kPartFace || over_lid(e, x, y) || line[i] > 0.5f || lab[i].l < 68.0f || std::hypot(lab[i].a, lab[i].b) > 18.0f) continue;
                    if (std::hypot(x - ic2.x, y - ic2.y) > std::hypot(x - other.x, y - other.y)) continue;
                    if (skinD(i) < 6.0f && std::hypot(lab[i].a, lab[i].b) > 0.6f * std::hypot(skin.c[0].a, skin.c[0].b)) continue;
                    if (parts->at(x + 0.5f, y + 0.5f)[kAnimeEyes] > 0.55f) label[i] = white;
                }
        }
        {
            // Olho que não é redondo (desenho chapado, íris quadrada): a cor da íris vai até
            // onde ela vai no desenho, sem atravessar traço, branco nem pele. O que ficasse de
            // fora do disco sobraria parado quando o olhar se move ou o olho pisca.
            const auto colored = [&](usize i) {
                return lab[i].l > 14.0f && std::hypot(lab[i].a, lab[i].b) > 20.0f && skinD(i) > 18.0f && (hair.empty() || hair.distance(lab[i]) > 14.0f);
            };
            std::vector<usize> flow, grown;
            std::vector<u8> seen(n, 0);
            for (i32 y = b.y0; y < b.y1; ++y)
                for (i32 x = b.x0; x < b.x1; ++x)
                    if (const usize i = at(x, y); label[i] == irisRole && colored(i)) { flow.push_back(i); seen[i] = 1; }
            const f32 inside = static_cast<f32>(flow.size());
            bool spilled = false;
            for (usize head = 0; head < flow.size(); ++head) {
                const usize i = flow[head];
                const i32 x = static_cast<i32>(i % w), y = static_cast<i32>(i / w);
                for (const auto& d : {std::array<i32, 2>{0, -1}, {0, 1}, {-1, 0}, {1, 0}}) {
                    const i32 nx = x + d[0], ny = y + d[1];
                    if (nx < b.x0 || ny < b.y0 || nx >= b.x1 || ny >= b.y1) continue;
                    const usize t = at(nx, ny);
                    if (seen[t] || !vis[t] || label[t] == kPartGlasses || !colored(t) || dist(lab[t], lab[i]) > 24.0f) continue;
                    seen[t] = 1;
                    flow.push_back(t);
                    if (label[t] == irisRole) continue;
                    grown.push_back(t);
                    // Encostou no limite da busca: é maquiagem ou roupa da mesma cor, não a íris.
                    spilled |= !reach2(nx, ny);
                }
            }
            if (!spilled && inside > 0.1f * ir2.x * ir2.y && static_cast<f32>(grown.size()) < 1.2f * inside)
                for (const usize t : grown) label[t] = irisRole;
        }
        {
            // Sombra clara e larga em cima do olho não é cílio: ela desceria com ele ao piscar.
            std::vector<u8> m(n, 0);
            for (i32 y = b.y0; y < b.y1; ++y) for (i32 x = b.x0; x < b.x1; ++x) if (const usize i = at(x, y); label[i] == lash) m[i] = lab[i].l > 52.0f;
            std::vector<u8> core = m;
            const i32 thin = std::max(1, static_cast<i32>(std::lround(0.10f * rx2)));
            morph(core, w, h, thin, false);
            morph(core, w, h, thin + 1, true);
            for (i32 y = b.y0; y < b.y1; ++y) for (i32 x = b.x0; x < b.x1; ++x) if (const usize i = at(x, y); m[i] && core[i])
                // Clara e sem cor num rosto de pele colorida: é o próprio branco do olho.
                label[i] = lab[i].l > 68.0f && std::hypot(lab[i].a, lab[i].b) < 12.0f && dist(lab[i], skin.c[0]) > 16.0f ? white : static_cast<u8>(kPartFace);
        }
        {
            // Pedaço de "cílio" sem nada escuro é a dobra da pálpebra: fica no rosto.
            std::vector<u8> m(n, 0);
            for (i32 y = b.y0; y < b.y1; ++y) for (i32 x = b.x0; x < b.x1; ++x) m[at(x, y)] = label[at(x, y)] == lash;
            std::vector<i32> lid;
            std::vector<u32> larea;
            components(m, w, h, lid, larea);
            std::vector<u32> inkOf(larea.size(), 0);
            for (i32 y = b.y0; y < b.y1; ++y) for (i32 x = b.x0; x < b.x1; ++x) if (lid[at(x, y)] >= 0 && lab[at(x, y)].l < 30.0f) ++inkOf[static_cast<usize>(lid[at(x, y)])];
            for (i32 y = b.y0; y < b.y1; ++y) for (i32 x = b.x0; x < b.x1; ++x) { const i32 q = lid[at(x, y)]; if (q >= 0 && inkOf[static_cast<usize>(q)] * 12 < larea[static_cast<usize>(q)]) label[at(x, y)] = kPartFace; }
        }
        for (u32 pass = 0; pass < static_cast<u32>(px) + 1; ++pass) {
            // A borda suja (meio pele, meio olho) acompanha o olho: piscando, não sobra no rosto.
            const std::vector<u8> was = label;
            for (i32 y = std::max(b.y0, 1); y < std::min(b.y1, H - 1); ++y)
                for (i32 x = std::max(b.x0, 1); x < std::min(b.x1, W - 1); ++x) {
                    const usize i = at(x, y);
                    if (was[i] != kPartFace || (skinD(i) < 5.0f && line[i] < 0.3f)) continue;
                    u8 near = 255;
                    for (const auto& d : {std::array<i32, 2>{0, -1}, {0, 1}, {-1, 0}, {1, 0}}) { const u8 q = was[at(x + d[0], y + d[1])]; if (q == lash || q == irisRole || q == white) near = std::min(near, q); }
                    if (near == 255) continue;
                    label[i] = near == lash ? lash : y + 0.5f < ic2.y - 0.5f * ir2.y ? lash : near;
                }
        }
        // Voto 3×3 entre as peças do olho: sem pixel perdido.
        for (u32 pass = 0; pass < 2; ++pass) {
            const std::vector<u8> was = label;
            for (i32 y = std::max(b.y0, 1); y < std::min(b.y1, H - 1); ++y)
                for (i32 x = std::max(b.x0, 1); x < std::min(b.x1, W - 1); ++x) {
                    const u8 k = was[at(x, y)];
                    if (k != white && k != irisRole && k != lash && k != kPartFace) continue;
                    u32 same = 0, c4[4] = {};
                    const u8 set[4] = {white, irisRole, lash, kPartFace};
                    for (i32 dy = -1; dy <= 1; ++dy) for (i32 dx = -1; dx <= 1; ++dx) { const u8 q = was[at(x + dx, y + dy)]; same += q == k; for (u32 t = 0; t < 4; ++t) c4[t] += q == set[t]; }
                    const u32 m = static_cast<u32>(std::max_element(c4, c4 + 4) - c4);
                    if (same <= 3 && c4[m] >= 5) label[at(x, y)] = set[m];
                }
        }
    }
    if (out.drawing) {
        // Pele lisa ligada ao rosto, dentro da elipse da íris, é rosto: a íris não leva uma
        // meia-lua de pele (que correria por cima dos óculos ou do contorno no piscar).
        std::vector<usize> queue;
        const auto bare = [&](usize i) { return (label[i] == kPartIrisL || label[i] == kPartIrisR) && skinD(i) < 2.5f && line[i] < 0.3f; };
        for (usize i = 0; i < n; ++i) if (label[i] == kPartFace && skinD(i) < 4.0f) queue.push_back(i);
        // O aro dos óculos separa a pele de dentro da de fora: ela entra pelo lado dele.
        for (i32 y = 1; y + 1 < H; ++y)
            for (i32 x = 1; x + 1 < W; ++x) {
                const usize i = at(x, y);
                if (bare(i) && (label[i - 1] == kPartGlasses || label[i + 1] == kPartGlasses || label[i - w] == kPartGlasses || label[i + w] == kPartGlasses)) { label[i] = kPartFace; queue.push_back(i); }
            }
        for (usize head = 0; head < queue.size(); ++head) {
            const usize i = queue[head];
            const i32 x = static_cast<i32>(i % w), y = static_cast<i32>(i / w);
            const i32 nb[4][2] = {{x, y + 1}, {x - 1, y}, {x + 1, y}, {x, y - 1}};
            for (const auto& q : nb) {
                if (q[0] < 0 || q[1] < 0 || q[0] >= W || q[1] >= H) continue;
                const usize t = at(q[0], q[1]);
                if (bare(t)) { label[t] = kPartFace; queue.push_back(t); }
            }
        }
    }
    {
        // Boca: foto = os lábios dos pontos; desenho = o que não é pele em volta deles.
        Vec2 c = centroid(lips);
        f32 rx = 0.0f, ry = 0.0f;
        for (const Vec2& q : lips) { rx = std::max(rx, std::fabs(q.x - c.x)); ry = std::max(ry, std::fabs(q.y - c.y)); }
        if (!out.drawing) {
            // Aberta = vão entre os lábios de dentro (pontos 13/14, cantos 78/308).
            const Vec2 gap = face.at(14) - face.at(13), wide = face.at(308) - face.at(78);
            out.mouthOpen = gap.length() > 0.11f * std::max(wide.length(), 1.0f) ? 1 : 0;
            out.mouthL = face.at(61);
            out.mouthR = face.at(291);
            if (out.mouthL.x > out.mouthR.x) std::swap(out.mouthL, out.mouthR);
            // Com folga de pele em volta: a sombra dos cantos anda com os lábios
            // e o rosto por baixo é preenchido com pele limpa.
            const f32 slack = 0.2f * rx;
            const Box b = box(c.x - rx - slack, c.y - ry - slack, c.x + rx + slack, c.y + ry + slack);
            for (i32 y = b.y0; y < b.y1; ++y) for (i32 x = b.x0; x < b.x1; ++x) if (onFace(at(x, y)) && signed_distance(lips, x + 0.5f, y + 0.5f) <= slack) label[at(x, y)] = kPartMouth;
        } else {
            const f32 ex = std::max(1.35f * rx, 0.28f * halfW), ey = std::max(1.7f * ry, 0.16f * halfH);
            Box b = box(c.x - ex, c.y - ey, c.x + ex, c.y + ey);
            // Boca enorme (grito, riso): os pontos ficam na língua. A caixa cresce
            // enquanto o miolo, que não é pele, passar da borda dela.
            const Box first = b, most = box(c.x - 0.85f * halfW, std::max(face.at(4).y, std::max(eyeC[0].y + 1.05f * eyeE[0].y, eyeC[1].y + 1.05f * eyeE[1].y)), c.x + 0.85f * halfW, chin.y - 0.02f * halfH);
            for (u32 round = 0; round < 12 && face.drawn; ++round) {
                const auto crossing = [&](i32 x0, i32 y0, i32 x1, i32 y1) {
                    i32 hit = 0, all = 0;
                    for (i32 y = y0; y < y1; ++y) for (i32 x = x0; x < x1; ++x) { ++all; hit += onFace(at(x, y)) && skinD(at(x, y)) > 12.0f; }
                    return all > 0 && hit * 5 > all;
                };
                Box g = b;
                const i32 sx = std::max(2, static_cast<i32>(0.08f * halfW)), sy = std::max(2, static_cast<i32>(0.08f * halfH));
                if (crossing(b.x0, b.y0, std::min(b.x0 + 1, b.x1), b.y1)) g.x0 = std::max(most.x0, b.x0 - sx);
                if (crossing(std::max(b.x1 - 1, b.x0), b.y0, b.x1, b.y1)) g.x1 = std::min(most.x1, b.x1 + sx);
                if (crossing(b.x0, b.y0, b.x1, std::min(b.y0 + 1, b.y1))) g.y0 = std::max(std::min(most.y0, b.y0), b.y0 - sy);
                if (crossing(b.x0, std::max(b.y1 - 1, b.y0), b.x1, b.y1)) g.y1 = std::min(std::max(most.y1, b.y1), b.y1 + sy);
                if (g.x0 == b.x0 && g.x1 == b.x1 && g.y0 == b.y0 && g.y1 == b.y1) break;
                b = g;
            }
            if (b.x0 < first.x0 || b.x1 > first.x1 || b.y0 < first.y0 || b.y1 > first.y1) {
                const i32 s = std::max(2, static_cast<i32>(0.05f * halfW));
                b = Box{std::max(b.x0 - s, 0), std::max(b.y0 - s, 0), std::min(b.x1 + s, W), std::min(b.y1 + s, H)};
            }
            // O contorno do queixo e da bochecha não é boca: é o traço que encosta no
            // que fica atrás do rosto. (Personagem sem boca desenhada fica sem boca.)
            std::vector<u8> within(n);
            for (usize i = 0; i < n; ++i) within[i] = label[i] != kPartBackground && label[i] < kPartRoleCount && label[i] != kPartNeck && label[i] != kPartBody && label[i] != kPartHairBack;
            const std::vector<f32> rim = inner_distance(within, w, h);
            const f32 contour = 2.0f * pen + 2.0f;
            std::vector<u8> m(n, 0);
            for (i32 y = b.y0; y < b.y1; ++y) for (i32 x = b.x0; x < b.x1; ++x) m[at(x, y)] = onFace(at(x, y)) && rim[at(x, y)] > contour && (skinD(at(x, y)) > 8.0f || line[at(x, y)] > 0.5f);
            std::vector<u8> joined = m;
            morph(joined, w, h, px, true);
            std::vector<i32> id;
            std::vector<u32> area;
            components(joined, w, h, id, area);
            std::vector<f32> score(area.size(), 0.0f);
            for (i32 y = b.y0; y < b.y1; ++y)
                for (i32 x = b.x0; x < b.x1; ++x) {
                    const i32 q = id[at(x, y)];
                    if (q < 0 || !m[at(x, y)]) continue;
                    const f32 dx = (x + 0.5f - c.x) / ex, dy = (y + 0.5f - c.y) / ey;
                    score[static_cast<usize>(q)] += std::exp(-3.0f * (dx * dx + dy * dy));
                }
            // O que sobrou do contorno é comprido e encostado nele: também não é boca.
            std::vector<u32> total(area.size(), 0), near(area.size(), 0);
            for (i32 y = b.y0; y < b.y1; ++y)
                for (i32 x = b.x0; x < b.x1; ++x) {
                    const usize i = at(x, y);
                    if (id[i] < 0 || !m[i]) continue;
                    ++total[static_cast<usize>(id[i])];
                    near[static_cast<usize>(id[i])] += rim[i] <= contour + 2.0f;
                }
            // E embaixo da boca há queixo: sem pele por baixo é a sombra do pescoço.
            std::vector<u32> cols(area.size(), 0), chinned(area.size(), 0);
            for (i32 x = b.x0; x < b.x1; ++x) {
                i32 open = -1;
                for (i32 y = b.y0; y < H; ++y) {
                    const usize i = at(x, y);
                    if (y < b.y1 && m[i] && id[i] >= 0) { if (open != id[i]) ++cols[static_cast<usize>(id[i])]; open = id[i]; continue; }
                    if (open < 0) { if (y >= b.y1) break; continue; }
                    if (!within[i]) break;
                    if (onFace(i) && skinD(i) < 6.0f && line[i] < 0.3f && rim[i] > contour) { ++chinned[static_cast<usize>(open)]; open = -1; }
                }
            }
            for (usize q = 0; q < score.size(); ++q) if (near[q] * 8u > total[q] || chinned[q] * 5u < cols[q] * 2u) score[q] = 0.0f;
            if (!score.empty() && *std::max_element(score.begin(), score.end()) > 0.0f) {
                const i32 pick = static_cast<i32>(std::max_element(score.begin(), score.end()) - score.begin());
                std::vector<u8> sel(n, 0);
                std::vector<Vec2> pts;
                for (i32 y = b.y0; y < b.y1; ++y) for (i32 x = b.x0; x < b.x1; ++x) if (id[at(x, y)] == pick && m[at(x, y)]) { sel[at(x, y)] = 1; pts.push_back(Vec2{x + 0.5f, y + 0.5f}); }
                // Dentes e língua: o que o contorno cerca.
                const std::vector<Vec2> hull = convex(pts);
                f32 y0 = 1e30f, y1 = -1e30f;
                for (const Vec2& q : pts) { y0 = std::min(y0, q.y); y1 = std::max(y1, q.y); }
                const bool isOpen = y1 - y0 > 0.12f * halfH && static_cast<f32>(pts.size()) > 0.35f * (y1 - y0) * rx;
                out.mouthOpen = isOpen ? 1 : 0;
                for (i32 y = b.y0; y < b.y1; ++y)
                    for (i32 x = b.x0; x < b.x1; ++x) {
                        const usize i = at(x, y);
                        if (onFace(i) && (sel[i] || (isOpen && hull.size() > 2 && signed_distance(hull, x + 0.5f, y + 0.5f) <= 0.5f))) label[i] = kPartMouth;
                    }
                for (i32 pass = 0; pass <= px; ++pass) {
                    // O serrilhado do traço vai junto: a boca abre e não sobra risco na pele.
                    const std::vector<u8> was = label;
                    for (i32 y = std::max(b.y0 - 2 * px, 1); y < std::min(b.y1 + 2 * px, H - 1); ++y)
                        for (i32 x = std::max(b.x0 - 2 * px, 1); x < std::min(b.x1 + 2 * px, W - 1); ++x) {
                            const usize i = at(x, y);
                            if (was[i] != kPartFace || skinD(i) < 2.5f) continue;
                            if (was[i - 1] == kPartMouth || was[i + 1] == kPartMouth || was[i - w] == kPartMouth || was[i + w] == kPartMouth) label[i] = kPartMouth;
                        }
                }
            }
        }
    }
    for (u32 e = 0; e < 2; ++e) {
        std::vector<Vec2> ring;
        for (u16 i : brow_ring(e)) ring.push_back(face.at(i));
        const Vec2 c = centroid(ring), ec = centroid(eye[e]);
        f32 rx = 0.0f;
        for (const Vec2& q : ring) rx = std::max(rx, std::fabs(q.x - c.x));
        const u8 role2 = static_cast<u8>(kPartBrowL + e);
        const Box b = box(c.x - 1.4f * rx, c.y - (out.drawing ? 1.2f : 0.6f) * rx, c.x + 1.4f * rx, std::min(c.y + 0.6f * rx, ec.y));
        if (!out.drawing) {
            f32 s = 0.0f, k = 0.0f;
            for (i32 y = b.y0; y < b.y1; ++y) for (i32 x = b.x0; x < b.x1; ++x) if (onFace(at(x, y)) && signed_distance(ring, x + 0.5f, y + 0.5f) > 0.12f * rx) { s += lab[at(x, y)].l; k += 1.0f; }
            s /= std::max(k, 1.0f);
            for (i32 y = b.y0; y < b.y1; ++y)
                for (i32 x = b.x0; x < b.x1; ++x)
                    if (onFace(at(x, y)) && signed_distance(ring, x + 0.5f, y + 0.5f) <= 0.10f * rx && lab[at(x, y)].l < s - 4.0f) label[at(x, y)] = role2;
            continue;
        }
        std::vector<u8> m(n, 0);
        for (i32 y = b.y0; y < b.y1; ++y) for (i32 x = b.x0; x < b.x1; ++x) m[at(x, y)] = onFace(at(x, y)) && (skinD(at(x, y)) > 10.0f || line[at(x, y)] > 0.5f);
        std::vector<i32> id;
        std::vector<u32> area;
        components(m, w, h, id, area);
        std::vector<std::array<f32, 4>> ext(area.size(), std::array<f32, 4>{1e30f, 1e30f, -1e30f, -1e30f});
        for (i32 y = b.y0; y < b.y1; ++y)
            for (i32 x = b.x0; x < b.x1; ++x)
                if (id[at(x, y)] >= 0) {
                    auto& q = ext[static_cast<usize>(id[at(x, y)])];
                    q[0] = std::min(q[0], static_cast<f32>(x)); q[1] = std::min(q[1], static_cast<f32>(y));
                    q[2] = std::max(q[2], static_cast<f32>(x + 1)); q[3] = std::max(q[3], static_cast<f32>(y + 1));
                }
        i32 pick = -1;
        f32 best = 0.0f;
        for (usize q = 0; q < area.size(); ++q) {
            const f32 bw = ext[q][2] - ext[q][0], bh = ext[q][3] - ext[q][1], dx = (0.5f * (ext[q][0] + ext[q][2]) - c.x) / rx;
            if (bw < 0.45f * rx || bh > 0.8f * bw) continue;
            if (eye_zone(0.5f * (ext[q][0] + ext[q][2]), 0.5f * (ext[q][1] + ext[q][3]), 1.2f) < 1.0f) continue;
            f32 v = static_cast<f32>(area[q]) * std::min(bw / std::max(bh, 1.0f), 5.0f) / (1.0f + 2.0f * dx * dx);
            // Dois arcos, um sobre o outro: o de baixo é a dobra da pálpebra.
            for (usize t = 0; t < area.size(); ++t)
                if (t != q && area[t] * 2u > area[q] && ext[t][2] - ext[t][0] > 0.45f * rx && ext[t][3] - ext[t][1] < 0.8f * (ext[t][2] - ext[t][0]) && ext[t][3] < ext[q][1]
                    && std::min(ext[t][2], ext[q][2]) - std::max(ext[t][0], ext[q][0]) > 0.3f * bw) { v *= 0.25f; break; }
            if (v > best) { best = v; pick = static_cast<i32>(q); }
        }
        // Desenhada por cima da franja (o costume dos animes): traço fino e deitado no
        // meio da mecha. Vira peça própria e o cabelo continua inteiro por baixo.
        {
            const Box q = box(c.x - 1.6f * rx, c.y - 1.2f * rx, c.x + 1.6f * rx, std::min(c.y + 0.9f * rx, ec.y - 0.5f * eyeE[e].y));
            const i32 reach = std::max(2, static_cast<i32>(std::lround(0.14f * rx)));
            std::vector<u8> ridge(n, 0);
            for (i32 y = q.y0; y < q.y1; ++y)
                for (i32 x = q.x0; x < q.x1; ++x) {
                    const usize i = at(x, y);
                    if (label[i] != kPartHairFront || y - reach < 0 || y + reach >= H || x - reach < 0 || x + reach >= W) continue;
                    // Claro em cima e embaixo, mas não dos dois lados: risco deitado.
                    f32 up = -1.0f, down = -1.0f, left = -1.0f, right = -1.0f;
                    for (i32 k = 1; k <= reach; ++k) {
                        if (label[at(x, y - k)] == kPartHairFront) up = std::max(up, lab[at(x, y - k)].l);
                        if (label[at(x, y + k)] == kPartHairFront) down = std::max(down, lab[at(x, y + k)].l);
                        left = std::max(left, lab[at(x - k, y)].l);
                        right = std::max(right, lab[at(x + k, y)].l);
                    }
                    const f32 tall = std::min(up, down) - lab[i].l, wide = std::min(left, right) - lab[i].l;
                    ridge[i] = tall > 6.0f && tall > 1.5f * wide;
                }
            std::vector<u8> joined = ridge;
            const i32 bridge = std::max(1, static_cast<i32>(std::lround(0.07f * rx)));
            morph(joined, w, h, bridge, true);
            std::vector<i32> hid;
            std::vector<u32> harea;
            components(joined, w, h, hid, harea);
            std::vector<std::array<f32, 6>> he(harea.size(), std::array<f32, 6>{1e30f, 1e30f, -1e30f, -1e30f, 0.0f, 0.0f});
            for (i32 y = q.y0; y < q.y1; ++y)
                for (i32 x = q.x0; x < q.x1; ++x)
                    if (ridge[at(x, y)] && hid[at(x, y)] >= 0) {
                        auto& t = he[static_cast<usize>(hid[at(x, y)])];
                        t[0] = std::min(t[0], static_cast<f32>(x)); t[1] = std::min(t[1], static_cast<f32>(y));
                        t[2] = std::max(t[2], static_cast<f32>(x + 1)); t[3] = std::max(t[3], static_cast<f32>(y + 1));
                        t[4] += 1.0f; t[5] += static_cast<f32>(y);
                    }
            i32 chosen = -1;
            f32 top = 0.0f;
            for (usize k = 0; k < he.size(); ++k) {
                const auto& t = he[k];
                const f32 bw = t[2] - t[0], bh = t[3] - t[1], dx = (0.5f * (t[0] + t[2]) - c.x) / rx, dy = (t[5] / std::max(t[4], 1.0f) - c.y) / rx;
                if (bw < 0.8f * rx || bh > 0.6f * bw || t[4] / bw > 0.30f * rx || std::fabs(dx) > 0.6f) continue;
                const f32 v = bw / (1.0f + 2.0f * dx * dx + 1.5f * dy * dy);
                if (v > top) { top = v; chosen = static_cast<i32>(k); }
            }
            if (chosen >= 0 && (pick < 0 || ext[static_cast<usize>(pick)][2] - ext[static_cast<usize>(pick)][0] < he[static_cast<usize>(chosen)][2] - he[static_cast<usize>(chosen)][0])) {
                if (out.hairBrow.empty()) out.hairBrow.assign(n, 0);
                for (i32 y = q.y0; y < q.y1; ++y) for (i32 x = q.x0; x < q.x1; ++x) if (ridge[at(x, y)] && hid[at(x, y)] == chosen) out.hairBrow[at(x, y)] = static_cast<u8>(1 + e);
                pick = -1;
            }
        }
        if (pick >= 0) {
            // O traço interrompido por uma mecha (ou por um vão do desenho) é uma
            // sobrancelha só: entram os pedaços que seguem a linha do principal. A dobra
            // da pálpebra corre por baixo, paralela, e fica fora.
            f64 sx = 0.0, sy = 0.0, sxx = 0.0, sxy = 0.0, sk = 0.0;
            for (i32 y = b.y0; y < b.y1; ++y)
                for (i32 x = b.x0; x < b.x1; ++x)
                    if (id[at(x, y)] == pick) { const f64 u = x + 0.5 - c.x, v = y + 0.5 - c.y; sx += u; sy += v; sxx += u * u; sxy += u * v; sk += 1.0; }
            const f64 var = sxx / sk - sx / sk * (sx / sk);
            const f32 slope = var > 1.0 ? clampf(static_cast<f32>((sxy / sk - sx / sk * (sy / sk)) / var), -0.8f, 0.8f) : 0.0f;
            const auto& main = ext[static_cast<usize>(pick)];
            const f32 mx = c.x + static_cast<f32>(sx / sk), my = c.y + static_cast<f32>(sy / sk), body = static_cast<f32>(area[static_cast<usize>(pick)]) / std::max(main[2] - main[0], 1.0f);
            std::vector<u8> take(area.size(), 0);
            take[static_cast<usize>(pick)] = 1;
            for (usize q = 0; q < area.size(); ++q) {
                const f32 qx = 0.5f * (ext[q][0] + ext[q][2]), qy = 0.5f * (ext[q][1] + ext[q][3]);
                if (area[q] < 3u || static_cast<f32>(area[q]) > 2.5f * static_cast<f32>(area[static_cast<usize>(pick)]) || std::fabs(qx - c.x) > 1.35f * rx) continue;
                if (ext[q][3] - ext[q][1] > std::max(2.5f * body, 0.35f * rx) || eye_zone(qx, qy, 1.1f) < 1.0f) continue;
                // Longe do pedaço medido, a inclinação dele vale cada vez menos.
                const f32 apart = std::max({main[0] - qx, qx - main[2], 0.0f});
                if (std::fabs(qy - (my + slope * (qx - mx))) < std::max(0.16f * rx, 1.2f * body) + 0.25f * apart) take[q] = 1;
            }
            for (i32 y = b.y0; y < b.y1; ++y) for (i32 x = b.x0; x < b.x1; ++x) if (const i32 q = id[at(x, y)]; q >= 0 && take[static_cast<usize>(q)]) label[at(x, y)] = role2;
        }
    }
    if (out.drawing) {
        // Nariz de desenho: a marquinha entre os olhos e a boca.
        const Vec2 c = face.at(4);
        const f32 k = 0.2f * halfW;
        const Box b = box(c.x - k, c.y - k, c.x + k, c.y + k);
        std::vector<u8> m(n, 0);
        for (i32 y = b.y0; y < b.y1; ++y) for (i32 x = b.x0; x < b.x1; ++x) m[at(x, y)] = onFace(at(x, y)) && (skinD(at(x, y)) > 6.0f || line[at(x, y)] > 0.5f);
        morph(m, w, h, 1, true);
        std::vector<i32> id;
        std::vector<u32> area;
        components(m, w, h, id, area);
        for (i32 y = b.y0; y < b.y1; ++y)
            for (i32 x = b.x0; x < b.x1; ++x) {
                const i32 q = id[at(x, y)];
                if (q >= 0 && static_cast<f32>(area[static_cast<usize>(q)]) < 0.03f * halfW * halfW && onFace(at(x, y))) label[at(x, y)] = kPartNose;
            }
    }

    // --- 4b) Pontas e ilhas: a ponta da mecha que ficou na pele ou no fundo volta
    // para ela; lasca solta vai para a peça em volta. ---
    if (out.drawing && !hair.empty()) {
        const i32 reach = 6 * px + 2;
        std::vector<i32> steps(n, -1);
        std::vector<usize> queue;
        for (usize i = 0; i < n; ++i) if (label[i] == kPartHairFront || label[i] == kPartHairBack) { steps[i] = 0; queue.push_back(i); }
        for (usize head = 0; head < queue.size(); ++head) {
            const usize i = queue[head];
            if (steps[i] >= reach) continue;
            const i32 x = static_cast<i32>(i % w), y = static_cast<i32>(i / w);
            const i32 nb[4][2] = {{x, y + 1}, {x - 1, y}, {x + 1, y}, {x, y - 1}};
            for (const auto& q : nb) {
                if (q[0] < 0 || q[1] < 0 || q[0] >= W || q[1] >= H) continue;
                const usize t = at(q[0], q[1]);
                if (steps[t] >= 0 || firm[t] || (label[t] != kPartFace && label[t] != kPartBackground)) continue;
                const f32 hd = hair.distance(lab[t]);
                // O contorno e a borda mole da mecha também são dela (menos em volta do olho).
                const bool rim = label[t] == kPartFace && label[i] == kPartHairFront && steps[i] < 3 * px + 1 && (line[t] > 0.3f || skinD(t) > 6.5f)
                              && eye_zone(static_cast<f32>(q[0]) + 0.5f, static_cast<f32>(q[1]) + 0.5f, 1.12f) > 1.0f;
                const bool take = label[t] == kPartFace ? rim || (hd < 15.0f && skinD(t) > 9.0f && hd < skinD(t))
                                                        : hd < 13.0f && (back.empty() || (back.distance(lab[t]) > 11.0f && hd < back.distance(lab[t])));
                if (!take) continue;
                steps[t] = steps[i] + 1;
                label[t] = label[i];
                queue.push_back(t);
            }
        }
    }
    if (out.drawing && !hair.empty() && !back.empty()) {
        // Fiapo do contorno que ficou no fundo, colado no cabelo: é da mecha (no
        // fundo ele ficaria parado quando ela anda).
        std::vector<u8> m(n, 0), grown(n, 0);
        for (usize i = 0; i < n; ++i) {
            m[i] = label[i] == kPartBackground && !firm[i] && back.distance(lab[i]) > 13.0f;
            grown[i] = label[i] == kPartHairFront || label[i] == kPartHairBack;
        }
        morph(grown, w, h, std::max(2, static_cast<i32>(std::lround(0.06f * halfW))), true);
        std::vector<i32> id;
        std::vector<u32> area;
        components(m, w, h, id, area);
        std::vector<u32> touching(area.size(), 0);
        for (usize i = 0; i < n; ++i) if (id[i] >= 0 && grown[i]) ++touching[static_cast<usize>(id[i])];
        for (usize i = 0; i < n; ++i) {
            if (id[i] < 0) continue;
            const usize q = static_cast<usize>(id[i]);
            if (static_cast<f32>(area[q]) < 0.015f * halfW * halfW && touching[q] * 3u >= area[q]) label[i] = kPartHairBack;
        }
    }
    if (out.drawing) {
        // O traço que contorna a roupa (roupa de um lado, fundo do outro) é da
        // roupa, mesmo quando tem a cor do cabelo.
        const i32 thin = std::max(2, static_cast<i32>(std::lround(0.08f * halfW)));
        for (i32 y = std::max(static_cast<i32>(chin.y), 0); y < H; ++y)
            for (i32 x = 0; x < W;) {
                const u8 l = label[at(x, y)];
                if (l != kPartHairFront && l != kPartHairBack) { ++x; continue; }
                i32 end = x;
                while (end < W && (label[at(end, y)] == kPartHairFront || label[at(end, y)] == kPartHairBack)) ++end;
                if (end - x <= thin && x > 0 && end < W) {
                    const u8 a = label[at(x - 1, y)], b = label[at(end, y)];
                    const auto outside = [](u8 q) { return q == kPartBackground || q >= kPartRoleCount; };
                    i32 ink = 0;
                    for (i32 k = x; k < end; ++k) ink += lab[at(k, y)].l < 38.0f;
                    if (ink * 2 < end - x) { x = end; continue; }   // mecha clara de verdade
                    if ((a == kPartBody && outside(b)) || (b == kPartBody && outside(a)))
                        for (i32 k = x; k < end; ++k) label[at(k, y)] = kPartBody;
                }
                x = end;
            }
    }
    {
        // Ilhas de cada peça: menores que uma fração do rosto, vão para a vizinha que mais encosta.
        const f32 tiny = out.drawing ? 0.004f * halfW * halfW : 0.0015f * halfW * halfW;
        for (const u8 role : {static_cast<u8>(kPartHairFront), static_cast<u8>(kPartHairBack), static_cast<u8>(kPartEyeWhiteL), static_cast<u8>(kPartEyeWhiteR),
                              static_cast<u8>(kPartIrisL), static_cast<u8>(kPartIrisR), static_cast<u8>(kPartLashL), static_cast<u8>(kPartLashR), static_cast<u8>(kPartNeck),
                              static_cast<u8>(kPartBody), static_cast<u8>(kPartBackground), static_cast<u8>(kPartAccessory)}) {
            std::vector<u8> m(n);
            for (usize i = 0; i < n; ++i) m[i] = label[i] == role;
            std::vector<i32> id;
            std::vector<u32> area;
            components(m, w, h, id, area);
            if (area.size() < 2) continue;
            const u32 largest = *std::max_element(area.begin(), area.end());
            // A franja é uma peça só: pedaço solto dela abaixo do rosto é mecha de trás.
            const f32 limit = role == kPartBody && out.drawing ? std::max(tiny, 0.03f * halfW * halfW) : role == kPartHairFront ? std::max(tiny, 0.03f * static_cast<f32>(largest)) : role == kPartEyeWhiteL || role == kPartEyeWhiteR ? 0.5f * tiny : tiny;
            std::vector<std::array<u32, kPartRoleCount>> touch(area.size(), std::array<u32, kPartRoleCount>{});
            for (usize i = 0; i < n; ++i) {
                if (id[i] < 0 || static_cast<f32>(area[static_cast<usize>(id[i])]) >= limit) continue;
                const i32 x = static_cast<i32>(i % w), y = static_cast<i32>(i / w);
                const i32 nb[4][2] = {{x, y + 1}, {x - 1, y}, {x + 1, y}, {x, y - 1}};
                for (const auto& q : nb)
                    if (q[0] >= 0 && q[1] >= 0 && q[0] < W && q[1] < H && label[at(q[0], q[1])] < kPartRoleCount && label[at(q[0], q[1])] != role) ++touch[static_cast<usize>(id[i])][label[at(q[0], q[1])]];
            }
            for (usize i = 0; i < n; ++i) {
                if (id[i] < 0 || static_cast<f32>(area[static_cast<usize>(id[i])]) >= limit) continue;
                const auto& t = touch[static_cast<usize>(id[i])];
                const usize best = static_cast<usize>(std::max_element(t.begin(), t.end()) - t.begin());
                if (t[best]) label[i] = static_cast<u8>(best);
            }
        }
    }

    if (out.drawing) {
        // Migalha de tinta que ficou no rosto em volta do olho: é do cílio, da mecha ou da
        // sobrancelha em que ela encosta (no rosto ela aparecia quando o olho fecha).
        f32 tone = 60.0f, heavy = 0.0f;
        for (usize c = 0; c < skin.c.size(); ++c) if (skin.w[c] > heavy) { heavy = skin.w[c]; tone = skin.c[c].l; }
        std::vector<u8> m(n, 0);
        for (i32 y = 0; y < H; ++y)
            for (i32 x = 0; x < W; ++x) {
                const usize i = at(x, y);
                m[i] = label[i] == kPartFace && skinD(i) > 8.0f && lab[i].l < tone - 12.0f && eye_zone(x + 0.5f, y + 0.5f, 1.8f) <= 1.0f;
            }
        std::vector<i32> id;
        std::vector<u32> area;
        components(m, w, h, id, area);
        // O encosto vale mais quanto mais parecida a tinta: entre o cílio e a mecha, o canto
        // do cílio é do cílio.
        std::vector<std::array<f32, kPartRoleCount>> touch(area.size(), std::array<f32, kPartRoleCount>{});
        for (i32 y = 1; y + 1 < H; ++y)
            for (i32 x = 1; x + 1 < W; ++x) {
                const usize i = at(x, y);
                if (id[i] < 0) continue;
                for (i32 dy = -1; dy <= 1; ++dy)
                    for (i32 dx = -1; dx <= 1; ++dx) {
                        const u8 r = label[at(x + dx, y + dy)];
                        if (r == kPartLashL || r == kPartLashR || r == kPartHairFront || r == kPartBrowL || r == kPartBrowR) touch[static_cast<usize>(id[i])][r] += 1.0f / (4.0f + dist(lab[i], lab[at(x + dx, y + dy)]));
                    }
            }
        for (usize i = 0; i < n; ++i) {
            if (id[i] < 0 || static_cast<f32>(area[static_cast<usize>(id[i])]) >= 0.006f * halfW * halfW) continue;
            const auto& t = touch[static_cast<usize>(id[i])];
            const usize best = static_cast<usize>(std::max_element(t.begin(), t.end()) - t.begin());
            if (t[best] > 0.0f) label[i] = static_cast<u8>(best);
        }
        // O canto do cílio que encosta na mecha caía nela, como se fosse o contorno dela. É
        // mais grosso que o traço do desenho e não tem cor de cabelo: é do cílio.
        for (u32 e = 0; e < 2; ++e) {
            const u8 lash = static_cast<u8>(kPartLashL + e);
            u32 size = 0;
            for (usize i = 0; i < n; ++i) {
                size += label[i] == lash;
                m[i] = label[i] == kPartHairFront && lab[i].l < 0.6f * tone && !hair.empty() && hair.distance(lab[i]) > 14.0f
                    && eye_zone(static_cast<f32>(i % w) + 0.5f, static_cast<f32>(i / w) + 0.5f, 1.5f) <= 1.0f;
            }
            const std::vector<f32> deep = inner_distance(m, w, h);
            components(m, w, h, id, area);
            std::vector<u8> thick(area.size(), 0), joined(area.size(), 0);
            for (i32 y = 1; y + 1 < H; ++y)
                for (i32 x = 1; x + 1 < W; ++x) {
                    const usize i = at(x, y);
                    if (id[i] < 0) continue;
                    thick[static_cast<usize>(id[i])] |= deep[i] > 1.35f * pen + 0.5f;
                    for (const usize j : {i - 1, i + 1, i - w, i + w}) joined[static_cast<usize>(id[i])] |= label[j] == lash && dist(lab[i], lab[j]) < 14.0f;
                }
            for (usize i = 0; i < n; ++i)
                if (id[i] >= 0 && thick[static_cast<usize>(id[i])] && joined[static_cast<usize>(id[i])] && area[static_cast<usize>(id[i])] < size) label[i] = lash;
        }
    }

    // --- 5) O rosto inteiro, com a testa que a franja esconde. ---
    {
        std::vector<Vec2> pts;
        for (i32 y = 0; y < H; ++y) {
            i32 lo = W, hi = -1;
            for (i32 x = 0; x < W; ++x) if (label[at(x, y)] == kPartFace && signed_distance(oval, x + 0.5f, y + 0.5f) < 0.12f * halfW) { lo = std::min(lo, x); hi = std::max(hi, x); }
            if (hi >= lo) { pts.push_back(Vec2{static_cast<f32>(lo), y + 0.5f}); pts.push_back(Vec2{static_cast<f32>(hi + 1), y + 0.5f}); }
        }
        for (const Vec2& p : oval) if (face_uv(p.x, p.y).y < 0.0f) pts.push_back(p);
        const std::vector<Vec2> hull = convex(pts);
        out.faceShape.assign(n, 0);
        if (hull.size() > 2) {
            f32 x0 = 1e30f, y0 = 1e30f, x1 = -1e30f, y1 = -1e30f;
            for (const Vec2& p : hull) { x0 = std::min(x0, p.x); x1 = std::max(x1, p.x); y0 = std::min(y0, p.y); y1 = std::max(y1, p.y); }
            const Box b = box(x0, y0, x1, y1);
            for (i32 y = b.y0; y < b.y1; ++y) for (i32 x = b.x0; x < b.x1; ++x) out.faceShape[at(x, y)] = inside(hull, x + 0.5f, y + 0.5f);
        }
    }
    if (out.drawing) {
        // A pele segue um pouco por baixo da raiz da franja: a testa mais alta que a
        // oval também precisa de fundo quando o cabelo anda.
        std::vector<u8> m(n, 0);
        for (usize i = 0; i < n; ++i) m[i] = label[i] == kPartFace;
        morph(m, w, h, std::max(2, static_cast<i32>(std::lround(0.2f * halfW))), true);
        for (usize i = 0; i < n; ++i)
            if (m[i] && label[i] == kPartHairFront && face_uv(static_cast<f32>(i % w) + 0.5f, static_cast<f32>(i / w) + 0.5f).y < -0.3f) out.faceShape[i] = 1;
    }
    // --- 6) O que o gerador de peças precisa: cor limpa, pescoço e o olho medido. ---
    out.source.assign(n, 0);
    std::vector<u8> nearOther(n, 0);
    for (usize i = 0; i < n; ++i) nearOther[i] = label[i] != kPartFace && label[i] != kPartNose && label[i] != kPartEars;
    morph(nearOther, w, h, px + 1, true);
    // O branco do olho atrás da íris é o branco, não a sombra nem o serrilhado dela.
    f32 whiteL[2] = {0.0f, 0.0f};
    for (u32 e = 0; e < 2 && out.drawing; ++e) {
        std::vector<f32> v;
        for (usize i = 0; i < n; ++i) if (label[i] == kPartEyeWhiteL + e && vis[i]) v.push_back(lab[i].l);
        if (v.size() < 12) continue;
        const auto k = v.begin() + static_cast<std::ptrdiff_t>(v.size() * 3 / 5);
        std::nth_element(v.begin(), k, v.end());
        whiteL[e] = *k - 7.0f;
    }
    for (usize i = 0; i < n; ++i) {
        if (!vis[i] || line[i] > 0.3f) continue;
        const u8 l = label[i];
        if ((l == kPartEyeWhiteL || l == kPartEyeWhiteR) && lab[i].l < whiteL[l - kPartEyeWhiteL]) continue;
        // A pálpebra fechada é pele limpa: o rosado da dobra não ensina cor.
        bool crease = false;
        for (u32 e = 0; e < 2 && out.drawing && l == kPartFace; ++e) {
            const i32 x = static_cast<i32>(i % w), y = static_cast<i32>(i / w);
            const Box& b = eyeBox[e];
            crease = crease || (x >= b.x0 && x < b.x1 && y >= b.y0 && y < b.y1 && dist(lab[i], skin.c[0]) > 5.5f);
        }
        // A maquiagem da pálpebra continua por baixo dos cílios: sem ela, a pele clara
        // aparecia num fio quando o olho descia.
        bool makeup = false;
        for (u32 e = 0; e < 2 && l == kPartFace; ++e) {
            const i32 x = static_cast<i32>(i % w), y = static_cast<i32>(i / w);
            const Box& b = eyeBox[e];
            makeup = makeup || (shaded[e] && x >= b.x0 && x < b.x1 && y >= b.y0 && y < b.y1 && over_lid(e, x, y + 1) && lab[i].l > 30.0f && line[i] < 0.3f);
        }
        out.source[i] = makeup ? true : l == kPartFace ? skinD(i) < 11.0f && !nearOther[i] && !crease : l == kPartHairBack ? hair.empty() || hair.distance(lab[i]) < 14.0f : true;
    }
    {
        // A coluna do pescoço logo abaixo do queixo: centro e meia largura medianos.
        std::vector<f32> mids, halves;
        const i32 y0 = std::clamp(static_cast<i32>(chin.y), 0, H), y1 = std::clamp(static_cast<i32>(chin.y + 0.5f * halfH), 0, H);
        for (i32 y = y0; y < y1; ++y) {
            i32 lo = W, hi = -1;
            for (i32 x = 0; x < W; ++x) if (label[at(x, y)] == kPartNeck) { lo = std::min(lo, x); hi = std::max(hi, x + 1); }
            if (hi > lo) { mids.push_back(0.5f * static_cast<f32>(lo + hi)); halves.push_back(0.5f * static_cast<f32>(hi - lo)); }
        }
        if (!mids.empty()) {
            std::nth_element(mids.begin(), mids.begin() + static_cast<std::ptrdiff_t>(mids.size() / 2), mids.end());
            std::nth_element(halves.begin(), halves.begin() + static_cast<std::ptrdiff_t>(halves.size() / 2), halves.end());
            out.neckX = mids[mids.size() / 2];
            out.neckHalf = std::min(halves[halves.size() / 2], 0.75f * halfW);
        }
    }
    for (u32 e = 0; e < 2 && out.drawing; ++e) {
        if (!out.irisFound[e]) continue;
        i32 last = -1;
        for (i32 y = eyeBox[e].y0; y < eyeBox[e].y1; ++y) for (i32 x = eyeBox[e].x0; x < eyeBox[e].x1; ++x) if (label[at(x, y)] == kPartIrisL + e) last = y;
        const f32 top = out.iris[e].y - out.irisR[e].y;
        if (last > top + 2.0f) { out.irisR[e].y = 0.5f * (static_cast<f32>(last) + 1.5f - top); out.iris[e].y = top + out.irisR[e].y; }
    }
    for (u32 e = 0; e < 2 && out.drawing; ++e) {
        // O olho do desenho é maior que o dos pontos: vale o que foi recortado.
        i32 x0 = W, y0 = H, x1 = 0, y1 = 0;
        const Box b = eyeBox[e];
        for (i32 y = b.y0; y < b.y1; ++y)
            for (i32 x = b.x0; x < b.x1; ++x) {
                const u8 l = label[at(x, y)];
                if (l != kPartEyeWhiteL + e && l != kPartIrisL + e) continue;
                x0 = std::min(x0, x); x1 = std::max(x1, x + 1); y0 = std::min(y0, y); y1 = std::max(y1, y + 1);
            }
        if (x1 - x0 < 3 || y1 - y0 < 3) continue;
        const f32 iw = 1.0f / static_cast<f32>(w), ih = 1.0f / static_cast<f32>(h);
        out.anchors.eye[e] = Vec2{0.5f * static_cast<f32>(x0 + x1) * iw, 0.5f * static_cast<f32>(y0 + y1) * ih};
        out.anchors.eyeR[e] = Vec2{0.5f * static_cast<f32>(x1 - x0) * iw, 0.5f * static_cast<f32>(y1 - y0) * ih};
    }
    report(0.8f);
    for (usize i = 0; i < plain.size(); ++i) if (plain[i]) { label[i] = kPartBackground; out.source[i] = 1; }
    out.role = std::move(label);
    return true;
}

face_rig::PartLabels labels_from_trace(Trace&& t) {
    PartLabels l;
    l.role = std::move(t.role);
    l.faceShape = std::move(t.faceShape);
    l.source = std::move(t.source);
    l.hairBrow = std::move(t.hairBrow);
    for (u32 e = 0; e < 2; ++e) { l.iris[e] = t.iris[e]; l.irisR[e] = t.irisR[e]; l.irisFound[e] = t.irisFound[e]; }
    l.chinY = t.chinY;
    l.mouthOpen = t.mouthOpen;
    l.mouthL = t.mouthL;
    l.mouthR = t.mouthR;
    l.drawing = t.drawing;
    l.neckX = t.neckX;
    l.neckHalf = t.neckHalf;
    l.glasses = t.glasses;
    l.traced = true;
    return l;
}

} // namespace aurea::character
