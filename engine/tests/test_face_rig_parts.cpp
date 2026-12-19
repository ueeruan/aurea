// =============================================================================
//  Rig 2D v2 — separar em partes (effects/FaceRigParts.hpp), sem GPU: as partes
//  somam de volta a imagem, cada parte cai onde devia (olhos nas âncoras,
//  cabelo em cima, óculos cruzando os dois olhos), o rosto preenchido sob os
//  olhos é pele (nada escuro), piscar não mexe nos óculos, a pálpebra corta o
//  olho, a física do cabelo é determinística (sem estado) e a pose neutra não
//  mexe em nada. A imagem de verdade (build/agents/rig108/input.rgba, 960×600)
//  entra quando existe. O render, o motor e salvar/reabrir: FaceRigGpu.inl.
// =============================================================================
#include "TestFramework.hpp"
#include "FaceRigFixture.hpp"

#include "aurea/ai/Inpaint.hpp"
#include "aurea/effects/FaceRigLimbs.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <vector>

using namespace aurea;
namespace fr = aurea::face_rig;

namespace {

const fr::Part* find_part(const fr::PartSet& s, u32 role) {
    for (const fr::Part& p : s.parts)
        if (p.role == role) return &p;
    return nullptr;
}

/// Centro (pesado pelo alfa) da parte, em px da imagem.
Vec2 part_center(const fr::Part& p) {
    f64 sx = 0, sy = 0, sw = 0;
    for (u32 y = 0; y < p.h; ++y)
        for (u32 x = 0; x < p.w; ++x) {
            const f64 a = p.rgba[(static_cast<usize>(y) * p.w + x) * 4 + 3] / 255.0;
            sx += (p.x0 + x + 0.5) * a; sy += (p.y0 + y + 0.5) * a; sw += a;
        }
    return sw > 0 ? Vec2{static_cast<f32>(sx / sw), static_cast<f32>(sy / sw)} : Vec2{-1e6f, -1e6f};
}

f32 to_linear(u8 v) {
    const f32 c = v / 255.0f;
    return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
}

/// Pior e média do erro (linear, pré-multiplicado, como o renderer compõe)
/// entre as partes compostas e a imagem.
void recomposite_error(const fr::PartSet& set, const std::vector<u8>& rgba, f64& worst, f64& mean) {
    std::vector<f32> pm;
    fr::composite_parts(set, pm);
    worst = 0.0;
    f64 sum = 0.0;
    const usize n = static_cast<usize>(set.width) * set.height;
    for (usize i = 0; i < n; ++i) {
        const f32 a = rgba[i * 4 + 3] / 255.0f;
        for (u32 k = 0; k < 4; ++k) {
            const f32 ref = k < 3 ? to_linear(rgba[i * 4 + k]) * a : a;
            const f64 e = std::fabs(static_cast<f64>(pm[i * 4 + k]) - ref);
            worst = std::max(worst, e);
            sum += e;
        }
    }
    mean = sum / static_cast<f64>(n * 4);
}

f32 luma(const u8* p) { return (0.299f * p[0] + 0.587f * p[1] + 0.114f * p[2]) / 255.0f; }

/// Pixels da parte `under` (onde ela existe) sob a parte `over`: o que estava
/// escondido e foi preenchido. Devolve quantos e quantos são escuros.
void hidden_under(const fr::PartSet& set, u32 over, u32 under, u32& count, u32& dark) {
    count = dark = 0;
    const fr::Part* o = find_part(set, over);
    const fr::Part* u = find_part(set, under);
    if (!o || !u) return;
    for (u32 y = 0; y < o->h; ++y)
        for (u32 x = 0; x < o->w; ++x) {
            if (o->rgba[(static_cast<usize>(y) * o->w + x) * 4 + 3] < 250) continue;
            const u32 gx = o->x0 + x, gy = o->y0 + y;
            if (gx < u->x0 || gy < u->y0 || gx >= u->x0 + u->w || gy >= u->y0 + u->h) continue;
            const u8* p = &u->rgba[(static_cast<usize>(gy - u->y0) * u->w + (gx - u->x0)) * 4];
            if (p[3] < 250) continue;   // ali a parte de baixo não existe (óculos sobre o cabelo)
            ++count;
            if (luma(p) < 0.45f) ++dark;
        }
}

bool load_real(std::vector<u8>& rgba) {
    const char* env = std::getenv("AUREA_FACERIG_IMAGE");
    const char* path = env && *env ? env : "../../../build/agents/rig108/input.rgba";
    FILE* f = std::fopen(path, "rb");
    if (!f) f = std::fopen("D:/Users/Ruan/Documents/Aureabeta/build/agents/rig108/input.rgba", "rb");
    if (!f) return false;
    rgba.assign(960u * 600u * 4u, 0);
    const usize got = std::fread(rgba.data(), 1, rgba.size(), f);
    std::fclose(f);
    return got == rgba.size();
}

} // namespace

AUREA_TEST(FaceRigParts, DrawnFaceSplitsIntoPartsThatSumBackToTheImage) {
    for (bool glasses : {false, true}) {
        const u32 W = 360, H = 440;
        face_rig_fixture::Truth t;
        const std::vector<u8> px = face_rig_fixture::anime_face(W, H, t, glasses);
        fr::Anchors a;
        AUREA_CHECK_EQ(fr::auto_place(px.data(), W, H, a), 2u);
        fr::PartSet set;
        AUREA_CHECK(fr::split_parts(px.data(), W, H, a, set));
        f64 worst = 0, mean = 0;
        recomposite_error(set, px, worst, mean);
        std::printf("\n    [%s] %zu partes, recomposição: pior %.4f média %.6f ", glasses ? "óculos" : "sem óculos",
                    set.parts.size(), worst, mean);
        AUREA_CHECK(worst < 0.012);
        AUREA_CHECK(mean < 1e-4);
        AUREA_CHECK_EQ(set.glasses, glasses);
        for (u32 role : {fr::kPartHairBack, fr::kPartBody, fr::kPartNeck, fr::kPartFace, fr::kPartIrisL, fr::kPartIrisR,
                         fr::kPartBrowL, fr::kPartBrowR, fr::kPartMouth, fr::kPartHairFront})
            AUREA_CHECK_MSG(find_part(set, role) != nullptr, fr::part_name(role));
        if (glasses) AUREA_CHECK(find_part(set, fr::kPartGlasses) != nullptr);
        // Cada parte onde devia: olhos nas âncoras, boca, cabelo em cima, corpo embaixo.
        for (u32 e = 0; e < 2; ++e)
            if (const fr::Part* iris = find_part(set, fr::kPartIrisL + e)) {
                const f32 d = (part_center(*iris) - t.eye[e]).length();
                std::printf("olho %u a %.1f px ", e, d);
                AUREA_CHECK(d < 0.35f * t.eyeR.x);
            }
        if (const fr::Part* m = find_part(set, fr::kPartMouth)) AUREA_CHECK((part_center(*m) - t.mouth).length() < 8.0f);
        if (const fr::Part* hb = find_part(set, fr::kPartHairBack)) AUREA_CHECK(part_center(*hb).y < t.face.y);
        if (const fr::Part* hf = find_part(set, fr::kPartHairFront)) AUREA_CHECK(part_center(*hf).y < t.eye[0].y);
        if (const fr::Part* b = find_part(set, fr::kPartBody)) AUREA_CHECK(part_center(*b).y > t.mouth.y);
        // O rosto sob os olhos e sob as sobrancelhas foi preenchido com pele (nada escuro).
        for (u32 over : {fr::kPartIrisL, fr::kPartIrisR, fr::kPartBrowL, fr::kPartBrowR, fr::kPartMouth}) {
            u32 count = 0, dark = 0;
            hidden_under(set, over, fr::kPartFace, count, dark);
            AUREA_CHECK(count > 0);
            AUREA_CHECK_MSG(dark == 0, fr::part_name(over));
        }
        // A íris continua por baixo do aro dos óculos (preenchida).
        if (glasses) {
            u32 count = 0, dark = 0;
            hidden_under(set, fr::kPartGlasses, fr::kPartFace, count, dark);
            AUREA_CHECK(count > 0 && dark == 0);
        }
        // Determinístico: separar de novo dá os mesmos bytes.
        fr::PartSet again;
        AUREA_CHECK(fr::split_parts(px.data(), W, H, a, again));
        bool same = again.parts.size() == set.parts.size();
        for (usize k = 0; same && k < set.parts.size(); ++k) same = again.parts[k].rgba == set.parts[k].rgba;
        AUREA_CHECK(same);
    }
}

AUREA_TEST(FaceRigParts, RealAnimeImageSeparatesGlassesEyesHairAndFace) {
    std::vector<u8> px;
    if (!load_real(px)) { std::printf(" (sem input.rgba: pulado) "); return; }
    const u32 W = 960, H = 600;
    fr::Anchors a;
    AUREA_CHECK(fr::auto_place(px.data(), W, H, a) >= 1u);
    fr::PartSet set;
    AUREA_CHECK(fr::split_parts(px.data(), W, H, a, set));
    f64 worst = 0, mean = 0;
    recomposite_error(set, px, worst, mean);
    std::printf("\n    %zu partes, recomposição: pior %.4f média %.6f ", set.parts.size(), worst, mean);
    AUREA_CHECK(worst < 0.012);
    AUREA_CHECK(mean < 1e-4);
    const fr::Rig rig = fr::rig_of(a, static_cast<f32>(W), static_cast<f32>(H));
    // Óculos: uma estrutura que cruza os dois olhos.
    AUREA_CHECK(set.glasses);
    if (const fr::Part* g = find_part(set, fr::kPartGlasses)) {
        std::printf("óculos x %u..%u y %u..%u ", g->x0, g->x0 + g->w, g->y0, g->y0 + g->h);
        AUREA_CHECK(static_cast<f32>(g->x0) < rig.eye[0].x && static_cast<f32>(g->x0 + g->w) > rig.eye[1].x);
        AUREA_CHECK(static_cast<f32>(g->y0) < rig.eye[0].y && static_cast<f32>(g->y0 + g->h) > rig.eye[0].y);
    } else AUREA_CHECK(false);
    for (u32 e = 0; e < 2; ++e) {
        const fr::Part* iris = find_part(set, fr::kPartIrisL + e);
        AUREA_CHECK(iris != nullptr);
        if (iris) {
            const f32 d = (part_center(*iris) - rig.eye[e]).length();
            std::printf("íris %u a %.1f px ", e, d);
            AUREA_CHECK(d < 1.2f * std::max(rig.eyeR[e].x, rig.eyeR[e].y));
        }
    }
    for (u32 role : {fr::kPartHairBack, fr::kPartHairFront, fr::kPartFace, fr::kPartBody, fr::kPartMouth, fr::kPartSideLocks})
        AUREA_CHECK_MSG(find_part(set, role) != nullptr, fr::part_name(role));
    if (const fr::Part* hb = find_part(set, fr::kPartHairBack)) AUREA_CHECK(static_cast<f32>(hb->y0) < rig.eye[0].y - rig.faceR.y);
    // O rosto escondido pelos olhos, óculos e boca virou pele.
    for (u32 over : {fr::kPartIrisL, fr::kPartIrisR, fr::kPartEyeWhiteL, fr::kPartEyeWhiteR, fr::kPartGlasses, fr::kPartMouth}) {
        u32 count = 0, dark = 0;
        hidden_under(set, over, fr::kPartFace, count, dark);
        std::printf("[%s %u/%u] ", fr::part_name(over), dark, count);
        // Os óculos passam também sobre a borda do rosto junto do cabelo (ali o
        // rosto fica com a cor de borda, não é preenchido): até 5 %.
        const u32 limit = over == fr::kPartGlasses ? 5u : 1u;
        AUREA_CHECK_MSG(dark * 100 <= count * limit, fr::part_name(over));
    }
}

AUREA_TEST(FaceRigParts, NeutralPoseKeepsEveryPartInPlaceAndBlinkSparesTheGlasses) {
    face_rig_fixture::Truth t;
    const std::vector<u8> px = face_rig_fixture::anime_face(360, 440, t, true);
    fr::Anchors a;
    (void)fr::auto_place(px.data(), 360, 440, a);
    const fr::Rig rig = fr::rig_of(a, 360.0f, 440.0f);
    const Vec2 lid{-0.7f, 0.85f};
    const fr::Pose neutral;
    for (u32 role = 0; role < fr::kPartRoleCount; ++role)
        for (f32 y = 0; y <= 440.0f; y += 11.0f)
            for (f32 x = 0; x <= 360.0f; x += 9.0f) {
                const Vec2 p{x, y};
                AUREA_CHECK((fr::part_displace(rig, neutral, role, fr::part_default_depth(role), Vec2{}, lid, p) - p).length() == 0.0f);
            }
    // Olhos fechados: os óculos não mexem um pixel; os cílios descem até a linha de baixo.
    fr::Pose closed;
    closed.eyeOpen[0] = closed.eyeOpen[1] = 0.0f;
    f32 glassesMove = 0.0f;
    for (f32 y = rig.eye[0].y - 40; y <= rig.eye[0].y + 40; y += 2.0f)
        for (f32 x = 60; x <= 300; x += 3.0f)
            glassesMove = std::max(glassesMove, (fr::part_displace(rig, closed, fr::kPartGlasses, 0.3f, Vec2{}, lid, Vec2{x, y}) - Vec2{x, y}).length());
    AUREA_CHECK(glassesMove == 0.0f);
    const Vec2 c = rig.eye[0], s = rig.eyeR[0];
    const f32 top = c.y + lid.x * s.y, low = c.y + lid.y * s.y;
    const Vec2 lash = fr::part_displace(rig, closed, fr::kPartLashL, 0.06f, Vec2{}, lid, Vec2{c.x, top});
    std::printf("\n    cílio %.2f -> %.2f (linha de baixo %.2f) ", top, lash.y, low);
    AUREA_CHECK_NEAR(lash.y, low, 0.05f);
    // A pálpebra: aberta não corta nada do olho; fechada corta até a linha de baixo.
    AUREA_CHECK(fr::lid_line(rig, 0, 0.0f, c.x, lid) < top);
    AUREA_CHECK(fr::lid_line(rig, 0, 1.0f, c.x, lid) >= low - 1e-3f);
    AUREA_CHECK(fr::lid_line(rig, 0, 0.5f, c.x, lid) > fr::lid_line(rig, 0, 0.0f, c.x, lid));
    // Virar: no mesmo ponto a franja anda mais que o rosto, o cabelo de trás bem menos, o corpo acompanha de leve.
    fr::Pose turn;
    turn.turn = 20.0f * kDeg2Rad;
    const Vec2 forehead{rig.face.x, rig.eye[0].y - 0.6f * rig.faceR.y};
    const f32 front = fr::part_displace(rig, turn, fr::kPartHairFront, 0.12f, Vec2{}, lid, forehead).x - forehead.x;
    const f32 face = fr::part_displace(rig, turn, fr::kPartFace, 0.0f, Vec2{}, lid, forehead).x - forehead.x;
    const Vec2 side{rig.face.x - 1.6f * rig.faceR.x, rig.face.y};   // solto do contorno do rosto
    const f32 back = fr::part_displace(rig, turn, fr::kPartHairBack, -0.25f, Vec2{}, lid, side).x - side.x;
    const Vec2 belly{rig.neck.x, 430.0f};
    std::printf("franja %.2f rosto %.2f trás %.2f ", front, face, back);
    // A cabeça inteira vai um pouco para o lado; contra ela, o cabelo de trás fica.
    AUREA_CHECK(front > face && face >= 0.0f && back < 0.6f * face);
    // O tronco acompanha com menos giro, só para o lado; o ombro (a silhueta) fica.
    const Vec2 chest{rig.neck.x, rig.neck.y + 0.6f * rig.faceR.y}, shoulder{rig.neck.x + 2.0f * rig.faceR.x, chest.y};
    const Vec2 torso = fr::part_displace(rig, turn, fr::kPartBody, 0.0f, Vec2{}, lid, chest) - chest;
    AUREA_CHECK(torso.x > 0.0f && torso.x < face + 0.3f * rig.faceR.x && torso.y == 0.0f);
    AUREA_CHECK((fr::part_displace(rig, turn, fr::kPartBody, 0.0f, Vec2{}, lid, shoulder) - shoulder).length() == 0.0f);
    AUREA_CHECK((fr::part_displace(rig, turn, fr::kPartBody, 0.0f, Vec2{}, lid, belly) - belly).length() <= torso.length());
    // Nada dobra sobre si mesmo: vizinhos continuam na mesma ordem no giro máximo.
    fr::Pose most;
    most.turn = 60.0f * kDeg2Rad;
    for (u32 role : {fr::kPartFace, fr::kPartHairFront, fr::kPartHairBack, fr::kPartBody, fr::kPartNeck})
        for (f32 y = 0; y <= 440.0f; y += 20.0f)
            for (f32 x = 0; x < 356.0f; x += 4.0f)
                AUREA_CHECK_MSG(fr::part_displace(rig, most, role, fr::part_default_depth(role), Vec2{}, lid, Vec2{x + 4.0f, y}).x
                                > fr::part_displace(rig, most, role, fr::part_default_depth(role), Vec2{}, lid, Vec2{x, y}).x, fr::part_name(role));
    // Frente e trás do cabelo: do lado da cabeça, onde se encostam, andam juntas.
    for (f32 y = rig.face.y - rig.faceR.y; y < rig.neck.y; y += 10.0f) {
        const Vec2 seam{rig.face.x + 1.1f * rig.faceR.x, y};
        const Vec2 d = fr::part_displace(rig, turn, fr::kPartHairFront, fr::part_default_depth(fr::kPartHairFront), Vec2{4.0f, 1.0f}, lid, seam)
                     - fr::part_displace(rig, turn, fr::kPartHairBack, fr::part_default_depth(fr::kPartHairBack), Vec2{4.0f, 1.0f}, lid, seam);
        AUREA_CHECK(d.length() < 0.02f * rig.faceR.x);
    }
}

AUREA_TEST(FaceRigParts, HairSpringIsDeterministicAndFollowsTheHead) {
    // Cabeça parada: nada balança.
    auto still = [](f64) { return Vec2{3.0f, -2.0f}; };
    AUREA_CHECK(fr::hair_chain(still, 2.0, 1.0f).still());
    // Cabeça que virou de repente em t = 1 s: logo depois o cabelo fica para
    // trás (o contrário do movimento); muito depois volta ao lugar.
    auto jump = [](f64 t) { return Vec2{t >= 1.0 ? 40.0f : 0.0f, 0.0f}; };
    const fr::HairMotion just = fr::hair_chain(jump, 1.1, 1.0f), later = fr::hair_chain(jump, 1.25, 1.0f), late = fr::hair_chain(jump, 6.0, 1.0f);
    std::printf("\n    logo depois %.2f px, bem depois %.4f px ", just.link[0].x, late.link[3].x);
    AUREA_CHECK(just.link[0].x < -5.0f);
    // A onda desce: quando a raiz já chegou, a ponta ainda está atrás.
    AUREA_CHECK(later.link[3].x < later.link[0].x - 10.0f);
    AUREA_CHECK(std::fabs(late.link[3].x) < 0.05f);
    // Sem estado: o mesmo instante dá o mesmo valor, em qualquer ordem de pedidos.
    const fr::HairMotion a1 = fr::hair_chain(jump, 1.3, 0.7f);
    (void)fr::hair_chain(jump, 4.0, 0.7f);
    const fr::HairMotion a2 = fr::hair_chain(jump, 1.3, 0.7f);
    for (u32 l = 0; l < fr::kHairLinks; ++l) AUREA_CHECK(a1.link[l].x == a2.link[l].x && a1.link[l].y == a2.link[l].y);
    AUREA_CHECK(fr::hair_chain(jump, 1.1, 0.0f).still());
    // Sem "Vida" ou sem "Cabelo solto" não há vento.
    AUREA_CHECK(fr::hair_wind(0.0f, 1.0f) == 0.0f && fr::hair_wind(1.0f, 0.0f) == 0.0f && fr::hair_wind(0.7f, 0.5f) > 0.5f);
    // A ponta balança, a raiz não.
    face_rig_fixture::Truth t;
    const std::vector<u8> px = face_rig_fixture::anime_face(360, 440, t);
    fr::Anchors an;
    (void)fr::auto_place(px.data(), 360, 440, an);
    const fr::Rig rig = fr::rig_of(an, 360.0f, 440.0f);
    AUREA_CHECK(fr::hair_hang(rig, fr::kPartHairBack, Vec2{rig.face.x, rig.hairTop.y}) < 0.05f);
    AUREA_CHECK(fr::hair_hang(rig, fr::kPartHairBack, Vec2{rig.face.x, rig.neck.y + 1.2f * rig.faceR.y}) > 0.95f);
    AUREA_CHECK(fr::hair_hang(rig, fr::kPartFace, Vec2{rig.face.x, 400.0f}) == 0.0f);
    // A onda não dobra a malha (vizinhos não se cruzam) e a frente casa com o cabelo de trás do lado da cabeça.
    const fr::Pose rest;
    for (u32 i = 0; i < 24; ++i) {
        fr::HairMotion m;
        m.wind = 1.5f;
        m.seconds = 0.37 * i;
        const auto at = [&](u32 role, Vec2 p) { return fr::part_displace(rig, rest, role, 0.0f, m, Vec2{-0.6f, 0.7f}, p); };
        for (f32 y = 0.0f; y < 436.0f; y += 12.0f)
            for (f32 x = 0.0f; x < 356.0f; x += 12.0f) {
                AUREA_CHECK(at(fr::kPartHairBack, Vec2{x + 4.0f, y}).x > at(fr::kPartHairBack, Vec2{x, y}).x);
                AUREA_CHECK(at(fr::kPartHairBack, Vec2{x, y + 4.0f}).y > at(fr::kPartHairBack, Vec2{x, y}).y);
            }
        const Vec2 seam{rig.face.x + 1.1f * rig.faceR.x, rig.face.y};
        AUREA_CHECK_NEAR((at(fr::kPartHairFront, seam) - at(fr::kPartHairBack, seam)).length(), 0.0f, 0.02f * rig.faceR.x);
    }
}

AUREA_TEST(FaceRigParts, PulledHairFollowsTheHandSwingsPastAndSettles) {
    fr::HairLive hair;
    AUREA_CHECK(!hair.moving());
    hair.pull = Vec2{60.0f, 0.0f};
    for (u32 i = 0; i < 90; ++i) hair.step(1.0 / 60.0);
    Vec2 held[fr::kHairLinks];
    hair.links(1.0f, held);
    AUREA_CHECK(held[0].x > 40.0f);   // a mecha foi com a mão
    // Solto: passa do lugar (balança) e depois para.
    hair.pull = Vec2{};
    f32 least = 0.0f;
    u32 frames = 0;
    for (; frames < 900 && hair.moving(); ++frames) {
        hair.step(1.0 / 60.0);
        Vec2 at[fr::kHairLinks];
        hair.links(1.0f, at);
        least = std::min(least, at[fr::kHairLinks - 1].x);
    }
    std::printf("\n    solto: passa %.1f px do lugar e para em %.1f s ", least, static_cast<f32>(frames) / 60.0f);
    AUREA_CHECK(least < -5.0f);
    AUREA_CHECK(frames > 30 && frames < 600);
    // Quadro travado (a tela parou 2 s) não explode a mola.
    hair.kick(Vec2{80.0f, 10.0f});
    hair.step(2.0);
    Vec2 late[fr::kHairLinks];
    hair.links(1.0f, late);
    for (const Vec2& l : late) AUREA_CHECK(std::isfinite(l.x) && std::isfinite(l.y) && l.length() < 400.0f);
}

AUREA_TEST(FaceRigParts, MembraneFillContinuesTheSurroundings) {
    // Degradê horizontal com um buraco no meio: o preenchimento continua o degradê.
    const u32 W = 64, H = 48;
    std::vector<f32> rgb(W * H * 3);
    std::vector<u8> known(W * H, 1), region(W * H, 0);
    for (u32 y = 0; y < H; ++y)
        for (u32 x = 0; x < W; ++x) {
            const usize i = static_cast<usize>(y) * W + x;
            const f32 v = static_cast<f32>(x) / (W - 1);
            rgb[i * 3] = v; rgb[i * 3 + 1] = 0.5f; rgb[i * 3 + 2] = 1.0f - v;
            if (x >= 20 && x < 44 && y >= 14 && y < 34) { known[i] = 0; region[i] = 1; rgb[i * 3] = rgb[i * 3 + 1] = rgb[i * 3 + 2] = 0.0f; }
        }
    fr::membrane_fill(rgb, known, region, W, H);
    f32 worst = 0.0f;
    for (u32 y = 14; y < 34; ++y)
        for (u32 x = 20; x < 44; ++x) {
            const usize i = static_cast<usize>(y) * W + x;
            worst = std::max(worst, std::fabs(rgb[i * 3] - static_cast<f32>(x) / (W - 1)));
            worst = std::max(worst, std::fabs(rgb[i * 3 + 1] - 0.5f));
        }
    std::printf("\n    erro no buraco %.4f ", worst);
    AUREA_CHECK(worst < 0.08f);
}

namespace {

/// Boneco de corpo inteiro (camisa azul, mangas vermelhas, calça verde, mãos de
/// pele) com as partes como build_parts as entrega: fundo, corpo e rosto.
struct Doll {
    static constexpr u32 W = 400, H = 640;
    std::vector<u8> rgba = std::vector<u8>(static_cast<usize>(W) * H * 4, 255);
    face_rig::PartSet set;
    face_rig::BodyJoints joints;
    face_rig::Anchors anchors;
    static f32 along(Vec2 p, Vec2 a, Vec2 b) {
        const Vec2 d = b - a;
        const f32 t = saturate(((p.x - a.x) * d.x + (p.y - a.y) * d.y) / d.length_sq());
        return (p - (a + d * t)).length();
    }
    Doll() {
        const Vec2 arm[2][3] = {{{140, 210}, {95, 310}, {70, 400}}, {{260, 210}, {305, 310}, {330, 400}}};
        const Vec2 leg[2][3] = {{{170, 400}, {160, 500}, {155, 600}}, {{230, 400}, {240, 500}, {245, 600}}};
        set.width = W;
        set.height = H;
        set.labels.assign(static_cast<usize>(W) * H, static_cast<u8>(face_rig::kPartBackground));
        face_rig::Part body, face;
        body.role = face_rig::kPartBody;
        face.role = face_rig::kPartFace;
        for (face_rig::Part* p : {&body, &face}) { p->w = W; p->h = H; p->rgba.assign(static_cast<usize>(W) * H * 4, 0); }
        for (u32 y = 0; y < H; ++y)
            for (u32 x = 0; x < W; ++x) {
                const Vec2 p{static_cast<f32>(x) + 0.5f, static_cast<f32>(y) + 0.5f};
                const usize i = static_cast<usize>(y) * W + x;
                i32 c[3] = {-1, 0, 0};
                const auto paint = [&](i32 r, i32 g, i32 b) { c[0] = r; c[1] = g; c[2] = b; };
                for (const auto& l : leg) if (along(p, l[0], l[1]) < 24 || along(p, l[1], l[2]) < 20) paint(40, 150, 70);
                if (p.x > 138 && p.x < 262 && p.y > 190 && p.y < 410) paint(50, 80, 200);
                for (const auto& a : arm) {
                    if (along(p, a[0], a[1]) < 22 || along(p, a[1], a[2]) < 18) paint(200, 40, 50);
                    const Vec2 tip = a[2] + (a[2] - a[1]) * 0.25f;
                    if (along(p, a[2], tip) < 15 && p.y > a[2].y) paint(240, 200, 170);
                }
                const bool head = (p - Vec2{200, 110}).length() < 70;
                if (c[0] >= 0 && !head) {
                    set.labels[i] = static_cast<u8>(face_rig::kPartBody);
                    for (u32 k = 0; k < 3; ++k) rgba[i * 4 + k] = body.rgba[i * 4 + k] = static_cast<u8>(c[k]);
                    body.rgba[i * 4 + 3] = 255;
                }
                if (head) {
                    set.labels[i] = static_cast<u8>(face_rig::kPartFace);
                    rgba[i * 4] = face.rgba[i * 4] = 240; rgba[i * 4 + 1] = face.rgba[i * 4 + 1] = 200; rgba[i * 4 + 2] = face.rgba[i * 4 + 2] = 170;
                    face.rgba[i * 4 + 3] = 255;
                }
            }
        set.parts.push_back(std::move(body));
        set.parts.push_back(std::move(face));
        anchors.face = Vec2{0.5f, 110.0f / H};
        anchors.faceR = Vec2{70.0f / W, 70.0f / H};
        anchors.neck = Vec2{0.5f, 185.0f / H};
        // COCO: ímpar = esquerda da pessoa = direita da imagem.
        for (u32 side = 0; side < 2; ++side)
            for (u32 k = 0; k < 3; ++k) {
                joints.joint[5 + 2 * k + side] = Vec3{arm[1 - side][k].x, arm[1 - side][k].y, 0.8f};
                joints.joint[11 + 2 * k + side] = Vec3{leg[1 - side][k].x, leg[1 - side][k].y, 0.8f};
            }
        joints.found = true;
    }
};

} // namespace

AUREA_TEST(FaceRigParts, FullBodySplitsArmsAndLegsWithTheirBones) {
    Doll d;
    face_rig::LimbBones limbs[face_rig::kLimbCount];
    const face_rig::PartSet before = d.set;
    AUREA_CHECK_EQ(face_rig::split_limbs(d.rgba.data(), Doll::W, Doll::H, d.anchors, d.joints, d.set, limbs), 4u);
    for (const face_rig::LimbBones& l : limbs) AUREA_CHECK(l.found && l.bends && l.hand);
    AUREA_CHECK(limbs[face_rig::kArmLeft].root.x < limbs[face_rig::kArmRight].root.x);
    const auto part = [&](u32 role) -> const face_rig::Part* {
        for (const face_rig::Part& p : d.set.parts) if (p.role == role) return &p;
        return nullptr;
    };
    const auto at = [](const face_rig::Part& p, u32 x, u32 y) -> const u8* {
        static constexpr u8 none[4] = {};
        return x < p.x0 || y < p.y0 || x >= p.x0 + p.w || y >= p.y0 + p.h ? none : &p.rgba[(static_cast<usize>(y - p.y0) * p.w + (x - p.x0)) * 4];
    };
    const face_rig::Part *arm = part(face_rig::kPartArmLeft), *body = part(face_rig::kPartBody), *leg = part(face_rig::kPartLegRight);
    AUREA_CHECK(arm && body && leg);
    if (!arm || !body || !leg) return;
    // A manga e a mão foram com o braço; o tronco não ficou com elas.
    AUREA_CHECK(at(*arm, 70, 395)[3] > 200 && at(*arm, 95, 310)[0] > 150);
    AUREA_CHECK(at(*arm, 66, 415)[3] > 200);
    AUREA_CHECK_EQ(static_cast<u32>(at(*body, 80, 360)[3]), 0u);
    AUREA_CHECK(at(*leg, 243, 560)[3] > 200);
    AUREA_CHECK_EQ(static_cast<u32>(at(*body, 243, 560)[3]), 0u);
    AUREA_CHECK(at(*body, 200, 300)[3] == 255 && at(*body, 200, 300)[2] > 150);
    // Somadas, as partes refazem o desenho.
    u32 wrong = 0;
    for (u32 y = 0; y < Doll::H; ++y)
        for (u32 x = 0; x < Doll::W; ++x) {
            if (d.set.labels[static_cast<usize>(y) * Doll::W + x] != face_rig::kPartBody) continue;
            f32 c[3] = {}, a = 0.0f;
            for (const face_rig::Part& p : d.set.parts) {
                const u8* q = at(p, x, y);
                const f32 k = static_cast<f32>(q[3]) / 255.0f;
                for (u32 m = 0; m < 3; ++m) c[m] = static_cast<f32>(q[m]) * k + c[m] * (1.0f - k);
                a = k + a * (1.0f - k);
            }
            const u8* o = &d.rgba[(static_cast<usize>(y) * Doll::W + x) * 4];
            if (a < 0.98f || std::fabs(c[0] - o[0]) + std::fabs(c[1] - o[1]) + std::fabs(c[2] - o[2]) > 24.0f) ++wrong;
        }
    std::printf("\n    pixels errados em repouso: %u ", wrong);
    AUREA_CHECK(wrong < 300);
    // Sem juntas, nada muda.
    face_rig::PartSet same = before;
    AUREA_CHECK_EQ(face_rig::split_limbs(d.rgba.data(), Doll::W, Doll::H, d.anchors, face_rig::BodyJoints{}, same, limbs), 0u);
    AUREA_CHECK_EQ(same.parts.size(), before.parts.size());
}

AUREA_TEST(FaceRigParts, LimbsBendAtTheJointsAndPosesReachTheSameAngles) {
    using namespace face_rig;
    Anchors a;
    LimbBones& arm = a.limb[kArmLeft];
    arm.found = arm.bends = arm.hand = true;
    arm.root = Vec2{0.4f, 0.3f};
    arm.mid = Vec2{0.35f, 0.5f};
    arm.end = Vec2{0.34f, 0.7f};
    arm.tip = Vec2{0.335f, 0.77f};
    arm.radius = 0.04f;
    const Rig rig = rig_of(a, 1000.0f, 1000.0f);
    const LimbBones& b = rig.limb[kArmLeft];
    // Parâmetros ocultos ida e volta.
    Vec2 stored[kParamCount]{};
    limbs_to([&](u32 p, Vec2 v) { stored[p] = v; }, a.limb);
    Anchors back;
    limbs_from([&](u32 p) { return stored[p]; }, back.limb);
    AUREA_CHECK(back.limb[kArmLeft].found && back.limb[kArmLeft].hand && !back.limb[kArmRight].found);
    AUREA_CHECK_NEAR(back.limb[kArmLeft].tip.y, 0.77f, 1e-6f);
    Pose rest;
    AUREA_CHECK_NEAR((limb_displace(rig, rest, kArmLeft, b.end) - b.end).length(), 0.0f, 1e-6f);
    Pose up;
    up.limb[kArmLeft][0] = 60.0f * kDeg2Rad;
    AUREA_CHECK(!is_neutral(up));
    const Vec2 wrist = limb_displace(rig, up, kArmLeft, b.end);
    AUREA_CHECK_NEAR((wrist - b.root).length(), (b.end - b.root).length(), 0.5f);   // gira no ombro, não estica
    AUREA_CHECK(wrist.x < b.end.x - 100.0f && wrist.y < b.end.y);                    // + afasta do corpo e sobe
    AUREA_CHECK_NEAR((limb_displace(rig, up, kArmRight, b.end) - b.end).length(), 0.0f, 1e-6f);
    // "Braços abertos": o braço e o antebraço acabam na horizontal.
    f32 degrees[kLimbParams];
    bool on[kLimbParams];
    AUREA_CHECK(body_pose(rig, 1, degrees, on));
    AUREA_CHECK(on[0] && !on[1]);
    Pose open;
    for (u32 k = 0; k < 3; ++k) open.limb[kArmLeft][k] = degrees[2 * k] * kDeg2Rad;
    const Vec2 elbow = limb_displace(rig, open, kArmLeft, b.mid), hand = limb_displace(rig, open, kArmLeft, b.tip);
    AUREA_CHECK(elbow.x < b.root.x - 150.0f && std::fabs(elbow.y - b.root.y) < 60.0f);
    AUREA_CHECK(hand.x < elbow.x - 150.0f && std::fabs(hand.y - b.root.y) < 80.0f);
    AUREA_CHECK(!body_pose(rig_of(Anchors{}, 100.0f, 100.0f), 2, degrees, on));
}

// A rede de preenchimento (ai/Inpaint, MI-GAN embutida) continua o que está em volta:
// buraco na divisa vermelho|azul sai vermelho à esquerda e azul à direita, e só o
// buraco muda.
AUREA_TEST(FaceRigParts, InpaintContinuesTheSurroundingsAndTouchesOnlyTheHole) {
    constexpr u32 W = 256, H = 192;
    std::vector<u8> rgb(W * H * 3), known(W * H, 1), paint(W * H, 0);
    for (u32 y = 0; y < H; ++y)
        for (u32 x = 0; x < W; ++x) {
            u8* p = &rgb[(y * W + x) * 3];
            p[0] = x < W / 2 ? 210 : 30; p[1] = 40; p[2] = x < W / 2 ? 40 : 200;
            if (x >= 98 && x < 158 && y >= 66 && y < 126) { paint[y * W + x] = 1; known[y * W + x] = 0; p[0] = p[1] = p[2] = 0; }
        }
    const std::vector<u8> before = rgb;
    AUREA_CHECK(ai::inpaint_rgb(rgb.data(), W, H, known.data(), paint.data()));
    usize changedOutside = 0;
    for (usize i = 0; i < static_cast<usize>(W) * H; ++i)
        if (!paint[i]) for (u32 k = 0; k < 3; ++k) changedOutside += rgb[i * 3 + k] != before[i * 3 + k];
    AUREA_CHECK(changedOutside == 0);
    const u8* left = &rgb[(96u * W + 104u) * 3];
    const u8* right = &rgb[(96u * W + 152u) * 3];
    AUREA_CHECK(left[0] > 120 && left[2] < 110);
    AUREA_CHECK(right[2] > 110 && right[0] < 120);
    // Sem nada para pintar, nada muda.
    std::vector<u8> none(W * H, 0), copy = before;
    (void)ai::inpaint_rgb(copy.data(), W, H, known.data(), none.data());
    AUREA_CHECK(copy == before);
}
