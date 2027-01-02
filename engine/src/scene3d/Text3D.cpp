// =============================================================================
//  Aurea / scene3d / Text3D.cpp
//
//  Triangulação: ear clipping com furos ligados à borda por pontes (o
//  algoritmo do earcut da Mapbox, sem o índice espacial — um glifo tem
//  poucas centenas de pontos). Contornos classificados pelo ANINHAMENTO
//  (par = borda, ímpar = furo), não pela orientação: TrueType e CFF giram ao
//  contrário e a fonte do aparelho pode ser qualquer uma.
// =============================================================================
#include "aurea/scene3d/Text3D.hpp"
#include "aurea/scene3d/Shape3D.hpp"
#include "aurea/scene3d/ModelBudget.hpp"
#include "aurea/effects/EffectRegistry.hpp"
#include "aurea/timeline/Layer.hpp"
#include "aurea/timeline/LayerAnimator.hpp"

#include "aurea/text/Text.hpp"
#include "aurea/text/TextTransform.hpp"
#include "aurea/text/FontManager.hpp"
#include "aurea/vector/Vector.hpp"
#include "aurea/vector/ContourTrace.hpp"
#include "aurea/scene3d/Image3D.hpp"
#include <filesystem>
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <memory>
#include <mutex>
#include <thread>
#include <unordered_map>

namespace aurea::scene3d {

ImportResult finalize_scene_asset(std::unique_ptr<SceneAsset> asset, const ImportOptions& options);

// -----------------------------------------------------------------------------
// Receita
// -----------------------------------------------------------------------------
namespace {

/// Um campo de material na receita: cor sRGB em hex + os escalares do PBR.
void write_material(std::string& out, const char* tag, const Text3DMaterial& m) {
    auto byte = [](f32 v) { return static_cast<unsigned>(std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f)); };
    // A cor vai em hex e os escalares separados por '/': sem o separador o
    // último dígito do hex colaria no começo do número ("ff80000.350").
    char buf[160];
    std::snprintf(buf, sizeof(buf), "%s=%02x%02x%02x/%.3f/%.3f/%.3f/%.3f;%se=%02x%02x%02x/%.2f;", tag, byte(m.color.x),
                  byte(m.color.y), byte(m.color.z), static_cast<double>(m.metallic), static_cast<double>(m.roughness),
                  static_cast<double>(m.specular), static_cast<double>(m.occlusion), tag, byte(m.emissive.x),
                  byte(m.emissive.y), byte(m.emissive.z), static_cast<double>(m.emissiveStrength));
    out += buf;
}

void read_material(const std::string& head, const char* tag, Text3DMaterial& m) {
    const usize at = head.find(std::string(tag) + "=");
    if (at == std::string::npos) return;
    const usize end = head.find(';', at);
    const std::string kv = head.substr(at + std::strlen(tag) + 1, (end == std::string::npos ? head.size() : end) - at - std::strlen(tag) - 1);
    // "#rrggbb" seguido de "/metal/rugos/espec/oclusao"
    if (kv.size() >= 6) {
        const unsigned long c = std::strtoul(kv.substr(0, 6).c_str(), nullptr, 16);
        m.color = Vec4{static_cast<f32>((c >> 16) & 0xFF) / 255.0f, static_cast<f32>((c >> 8) & 0xFF) / 255.0f,
                       static_cast<f32>(c & 0xFF) / 255.0f, 1.0f};
    }
    f32 v[4] = {m.metallic, m.roughness, m.specular, m.occlusion};
    usize i = 6;
    for (u32 k = 0; k < 4 && i < kv.size(); ++k) {
        if (kv[i] != '/') break;
        const usize j = kv.find('/', i + 1);
        v[k] = std::strtof(kv.substr(i + 1, (j == std::string::npos ? kv.size() : j) - i - 1).c_str(), nullptr);
        if (j == std::string::npos) break;
        i = j;
    }
    m.metallic = std::clamp(v[0], 0.0f, 1.0f);
    m.roughness = std::clamp(v[1], 0.0f, 1.0f);
    m.specular = std::clamp(v[2], 0.0f, 1.0f);
    m.occlusion = std::clamp(v[3], 0.0f, 1.0f);

    const std::string et = std::string(tag) + "e=";
    const usize e = head.find(et);
    if (e == std::string::npos) return;
    const usize eend = head.find(';', e);
    const std::string ekv = head.substr(e + et.size(), (eend == std::string::npos ? head.size() : eend) - e - et.size());
    if (ekv.size() >= 6) {
        const unsigned long c = std::strtoul(ekv.substr(0, 6).c_str(), nullptr, 16);
        m.emissive = Vec3{static_cast<f32>((c >> 16) & 0xFF) / 255.0f, static_cast<f32>((c >> 8) & 0xFF) / 255.0f,
                          static_cast<f32>(c & 0xFF) / 255.0f};
        if (ekv.size() > 7 && ekv[6] == '/')
            m.emissiveStrength = std::clamp(std::strtof(ekv.c_str() + 7, nullptr), 0.0f, 100.0f);
    }
}

} // namespace

std::string encode_text3d(const Text3DSpec& s) {
    auto byte = [](f32 v) { return static_cast<unsigned>(std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f)); };
    char head[160];
    std::snprintf(head, sizeof(head), "v2;d=%.4f;a=%u;c=%02x%02x%02x%02x;bv=%u%.4f/%.4f/%.3f/%u;",
                  static_cast<double>(s.depth), s.alignment, byte(s.color.x), byte(s.color.y), byte(s.color.z),
                  byte(s.color.w), s.bevel ? 1u : 0u, static_cast<double>(s.bevelWidth),
                  static_cast<double>(s.bevelDepth), static_cast<double>(s.bevelRoundness), s.bevelSegments);
    std::string out = std::string(kText3DScheme) + head;
    write_material(out, "m0", s.front_material());
    if (s.regionMaterials) {
        out += "rg=1;";
        write_material(out, "m1", s.side);
        write_material(out, "m2", s.bevelMat);
    } else {
        out += "rg=0;";
    }
    out += "font=";
    constexpr char hex[] = "0123456789abcdef";
    for (unsigned char c : s.fontPath) { out += hex[c >> 4]; out += hex[c & 15]; }
    out += ";texture=";
    for (unsigned char c : s.texturePath) { out += hex[c >> 4]; out += hex[c & 15]; }
    char anim[128];
    std::snprintf(anim, sizeof(anim), ";anim=%u/%.4f/%.4f/%.4f;", s.animation,
        double(s.animationDuration), double(s.animationStagger), double(s.animationAmount));
    // 0.5.4 Cartoon: só com o estilo ligado (a receita Padrão sai byte a byte
    // igual à de antes). lateral auto / brilho / contorno rrggbb / largura / lateral rrggbb.
    std::string toon;
    if (s.style == kText3DStyleCartoon) {
        char buf[96];
        std::snprintf(buf, sizeof(buf), ";toon=1/%u/%.3f/%02x%02x%02x/%.3f/%02x%02x%02x", s.toonSideAuto ? 1u : 0u,
                      static_cast<double>(s.toonHighlight), byte(s.outlineColor.x), byte(s.outlineColor.y),
                      byte(s.outlineColor.z), static_cast<double>(s.outlineWidth), byte(s.toonSideColor.x),
                      byte(s.toonSideColor.y), byte(s.toonSideColor.z));
        toon = buf;
    }
    if (s.style == kText3DStyleGlow) {
        char buf[128];
        std::snprintf(buf, sizeof(buf), ";glow=1/%02x%02x%02x/%02x%02x%02x/%.3f/%.3f/%.3f/%.2f/%u/%02x%02x%02x",
                      byte(s.glowColor.x), byte(s.glowColor.y), byte(s.glowColor.z), byte(s.glowEdgeColor.x),
                      byte(s.glowEdgeColor.y), byte(s.glowEdgeColor.z), static_cast<double>(s.glowSize),
                      static_cast<double>(s.glowStrength), static_cast<double>(s.dropLength), static_cast<double>(s.dropAngle),
                      s.toonSideAuto ? 1u : 0u, byte(s.toonSideColor.x), byte(s.toonSideColor.y), byte(s.toonSideColor.z));
        toon = buf;
    }
    std::string path;
    if (s.helix || s.helixRadius != 2.25f || s.helixTurns != 1.5f ||
        s.helixPitch != 1.1f || s.helixPhase != 0.0f) {
        char buf[112];
        std::snprintf(buf, sizeof(buf), ";helix=%u/%.4f/%.4f/%.4f/%.4f", s.helix ? 1u : 0u,
            double(s.helixRadius), double(s.helixTurns), double(s.helixPitch), double(s.helixPhase));
        path += buf;
    }
    if (s.tubular || s.tubeRadius != .045f) {
        char buf[64];
        std::snprintf(buf, sizeof(buf), ";tube=%u/%.5f", s.tubular ? 1u : 0u, double(s.tubeRadius));
        path += buf;
    }
    return out + anim + "glyphs=" + (s.separateGlyphs ? "1" : "0") + ";finish=" + std::to_string(std::min(s.surfaceFinish, 4u)) + toon + path + ";t=" + s.content;
}

bool decode_text3d(const std::string& src, Text3DSpec& out) {
    const std::string scheme = kText3DScheme;
    if (src.rfind(scheme, 0) != 0) return false;
    const usize t = src.find(";t=", scheme.size());
    if (t == std::string::npos) return false;
    const std::string head = src.substr(scheme.size(), t - scheme.size());
    Text3DSpec s;
    s.content = src.substr(t + 3);
    usize i = 0;
    while (i < head.size()) {
        usize j = head.find(';', i);
        if (j == std::string::npos) j = head.size();
        const std::string kv = head.substr(i, j - i);
        if (kv.rfind("font=", 0) == 0 || kv.rfind("texture=", 0) == 0) {
            std::string& path = kv.rfind("font=", 0) == 0 ? s.fontPath : s.texturePath;
            const usize begin = kv.find('=') + 1;
            auto digit = [](char c) -> int { if (c >= '0' && c <= '9') return c - '0'; if (c >= 'a' && c <= 'f') return c - 'a' + 10; return -1; };
            for (usize k = begin; k + 1 < kv.size(); k += 2) {
                int a = digit(kv[k]), b = digit(kv[k + 1]);
                if (a < 0 || b < 0 || (a == 0 && b == 0)) { path.clear(); break; }
                path += static_cast<char>((a << 4) | b);
            }
        } else if (kv.rfind("anim=", 0) == 0) {
            unsigned mode = 0; float duration = 2, stagger = .12f, amount = .3f;
            if (std::sscanf(kv.c_str() + 5, "%u/%f/%f/%f", &mode, &duration, &stagger, &amount) == 4) {
                s.animation = std::min(mode, 4u);
                s.animationDuration = std::isfinite(duration) ? std::clamp(duration, .2f, 30.f) : 2.f;
                s.animationStagger = std::isfinite(stagger) ? std::clamp(stagger, 0.f, 1.f) : .12f;
                s.animationAmount = std::isfinite(amount) ? std::clamp(amount, 0.f, 2.f) : .3f;
            }
        } else if (kv.rfind("toon=", 0) == 0) {
            // 0.5.4 Cartoon: "toon=1/auto/brilho/rrggbb/largura/rrggbb".
            unsigned on = 0, sideAuto = 1, outline = 0x1b192d, side = 0x9e334c;
            float highlight = .45f, width = 8.f;
            const int n = std::sscanf(kv.c_str() + 5, "%u/%u/%f/%6x/%f/%6x", &on, &sideAuto, &highlight, &outline, &width, &side);
            if (n >= 1 && on == 1) {
                auto rgb = [](unsigned c) {
                    return Vec4{static_cast<f32>((c >> 16) & 0xFF) / 255.0f, static_cast<f32>((c >> 8) & 0xFF) / 255.0f,
                                static_cast<f32>(c & 0xFF) / 255.0f, 1.0f};
                };
                s.style = kText3DStyleCartoon;
                if (n >= 2) s.toonSideAuto = sideAuto != 0;
                if (n >= 3) s.toonHighlight = highlight;
                if (n >= 4) s.outlineColor = rgb(outline);
                if (n >= 5) s.outlineWidth = width;
                if (n >= 6) s.toonSideColor = rgb(side);
            }
        } else if (kv.rfind("glow=", 0) == 0) {
            // 2.0.0 Brilho: "glow=1/meio/pontas/alcance/força/comprimento/direção/auto/lateral".
            unsigned on = 0, mid = 0, edge = 0, sideAuto = 1, side = 0;
            float size = .75f, strength = .75f, length = 0.f, angle = 45.f;
            if (std::sscanf(kv.c_str() + 5, "%u/%6x/%6x/%f/%f/%f/%f/%u/%6x", &on, &mid, &edge, &size, &strength, &length, &angle,
                            &sideAuto, &side) == 9 && on == 1) {
                auto rgb = [](unsigned c) {
                    return Vec4{static_cast<f32>((c >> 16) & 0xFF) / 255.0f, static_cast<f32>((c >> 8) & 0xFF) / 255.0f,
                                static_cast<f32>(c & 0xFF) / 255.0f, 1.0f};
                };
                s.style = kText3DStyleGlow;
                s.glowColor = rgb(mid); s.glowEdgeColor = rgb(edge);
                s.glowSize = size; s.glowStrength = strength;
                s.dropLength = length; s.dropAngle = angle;
                s.toonSideAuto = sideAuto != 0; s.toonSideColor = rgb(side);
            }
        } else if (kv.rfind("helix=", 0) == 0) {
            unsigned enabled = 0;
            float radius, turns, pitch, phase;
            if (std::sscanf(kv.c_str() + 6, "%u/%f/%f/%f/%f", &enabled, &radius, &turns, &pitch, &phase) == 5) {
                s.helix = enabled != 0;
                s.helixRadius = radius;
                s.helixTurns = turns;
                s.helixPitch = pitch;
                s.helixPhase = phase;
            }
        } else if (kv.rfind("tube=", 0) == 0) {
            unsigned enabled = 0;
            float radius;
            if (std::sscanf(kv.c_str() + 5, "%u/%f", &enabled, &radius) == 2) {
                s.tubular = enabled != 0;
                s.tubeRadius = radius;
            }
        } else if (kv == "glyphs=1") s.separateGlyphs = true;
        else if (kv.rfind("finish=", 0) == 0) s.surfaceFinish = std::min(4u, static_cast<u32>(std::strtoul(kv.c_str() + 7, nullptr, 10)));
        else if (kv.rfind("d=", 0) == 0) s.depth = std::strtof(kv.c_str() + 2, nullptr);
        else if (kv.rfind("a=", 0) == 0) s.alignment = static_cast<u32>(std::strtoul(kv.c_str() + 2, nullptr, 10));
        else if (kv.rfind("c=", 0) == 0 && kv.size() == 10) {
            const unsigned long c = std::strtoul(kv.c_str() + 2, nullptr, 16);
            s.color = Vec4{static_cast<f32>((c >> 24) & 0xFF) / 255.0f, static_cast<f32>((c >> 16) & 0xFF) / 255.0f,
                           static_cast<f32>((c >> 8) & 0xFF) / 255.0f, static_cast<f32>(c & 0xFF) / 255.0f};
        } else if (kv.rfind("bv=", 0) == 0) {
            s.bevel = kv.size() > 3 && kv[3] == '1';
            f32 v[3] = {s.bevelWidth, s.bevelDepth, s.bevelRoundness};
            usize p = 4;
            for (u32 k = 0; k < 3 && p < kv.size(); ++k) {
                const usize q = kv.find('/', p);
                v[k] = std::strtof(kv.substr(p, (q == std::string::npos ? kv.size() : q) - p).c_str(), nullptr);
                if (q == std::string::npos) { p = kv.size(); break; }
                p = q + 1;
            }
            if (p < kv.size()) s.bevelSegments = static_cast<u32>(std::strtoul(kv.c_str() + p, nullptr, 10));
            s.bevelWidth = std::clamp(v[0], 0.0f, 0.5f);
            s.bevelDepth = std::clamp(v[1], 0.0f, 0.5f);
            s.bevelRoundness = std::clamp(v[2], 0.0f, 1.0f);
        } else if (kv == "rg=1") {
            s.regionMaterials = true;
        }
        i = j + 1;
    }
    // A receita v1 só tinha a cor; nela não existe `m0=` e a cor do cabeçalho
    // já é o material da frente — e vale nas três regiões.
    if (head.find("m0=") != std::string::npos) {
        Text3DMaterial front;
        read_material(head, "m0", front);
        s.color = front.color;
        s.metallic = front.metallic;
        s.roughness = front.roughness;
        s.specular = front.specular;
        s.occlusion = front.occlusion;
        s.emissive = front.emissive;
        s.emissiveStrength = front.emissiveStrength;
    }
    s.side = s.front_material();
    s.bevelMat = s.front_material();
    if (s.regionMaterials) {
        read_material(head, "m1", s.side);
        read_material(head, "m2", s.bevelMat);
    }
    // Receita antiga ou gravada com um valor inválido ("d=nan", segmentos 0):
    // a mesma faixa que a edição usa, para a malha sair e a UI ler números sãos.
    sanitize_text3d(s);
    out = std::move(s);
    return true;
}

void sanitize_text3d(Text3DSpec& s) noexcept {
    auto unit = [](f32 v, f32 fallback) { return std::isfinite(v) ? std::clamp(v, 0.0f, 1.0f) : fallback; };
    auto range = [](f32 v, f32 lo, f32 hi, f32 fallback) { return std::isfinite(v) ? std::clamp(v, lo, hi) : fallback; };
    auto material = [&](Text3DMaterial& m) {
        m.color = Vec4{unit(m.color.x, 1.0f), unit(m.color.y, 1.0f), unit(m.color.z, 1.0f), unit(m.color.w, 1.0f)};
        m.metallic = unit(m.metallic, 0.0f);
        m.roughness = unit(m.roughness, 0.35f);
        m.specular = unit(m.specular, 1.0f);
        m.occlusion = unit(m.occlusion, 1.0f);
        m.emissive = Vec3{unit(m.emissive.x, 0.0f), unit(m.emissive.y, 0.0f), unit(m.emissive.z, 0.0f)};
        m.emissiveStrength = range(m.emissiveStrength, 0.0f, 100.0f, 1.0f);
    };
    s.depth = range(s.depth, 0.0f, 10.0f, 0.25f);
    s.alignment = std::min(s.alignment, 2u);
    s.bevelWidth = range(s.bevelWidth, 0.0f, 0.5f, 0.02f);
    s.bevelDepth = range(s.bevelDepth, 0.0f, 0.5f, 0.02f);
    s.bevelSegments = std::clamp(s.bevelSegments, 1u, 8u);
    s.bevelRoundness = unit(s.bevelRoundness, 1.0f);
    Text3DMaterial front = s.front_material();
    material(front);
    s.color = front.color; s.metallic = front.metallic; s.roughness = front.roughness; s.specular = front.specular;
    s.occlusion = front.occlusion; s.emissive = front.emissive; s.emissiveStrength = front.emissiveStrength;
    material(s.side);
    material(s.bevelMat);
    s.animation = std::min(s.animation, 4u);
    s.animationDuration = range(s.animationDuration, 0.2f, 30.0f, 2.0f);
    s.animationStagger = range(s.animationStagger, 0.0f, 1.0f, 0.12f);
    s.animationAmount = range(s.animationAmount, 0.0f, 2.0f, 0.3f);
    s.surfaceFinish = std::min(s.surfaceFinish, 4u);
    s.style = s.style <= kText3DStyleGlow ? s.style : kText3DStyleStandard;
    s.glowColor = Vec4{unit(s.glowColor.x, 0.24f), unit(s.glowColor.y, 0.44f), unit(s.glowColor.z, 0.95f), 1.0f};
    s.glowEdgeColor = Vec4{unit(s.glowEdgeColor.x, 0.40f), unit(s.glowEdgeColor.y, 0.78f), unit(s.glowEdgeColor.z, 0.88f), 1.0f};
    s.glowSize = range(s.glowSize, 0.0f, kText3DGlowMaxSize, 0.75f);
    s.glowStrength = unit(s.glowStrength, 0.75f);
    s.dropLength = range(s.dropLength, 0.0f, kText3DDropMaxLength, 0.0f);
    s.dropAngle = std::isfinite(s.dropAngle) ? std::remainder(s.dropAngle, 360.0f) : 45.0f;
    s.toonHighlight = unit(s.toonHighlight, 0.45f);
    s.outlineWidth = range(s.outlineWidth, 0.0f, kText3DOutlineMaxWidth, 8.0f);
    s.outlineColor = Vec4{unit(s.outlineColor.x, 0.1f), unit(s.outlineColor.y, 0.1f), unit(s.outlineColor.z, 0.18f), 1.0f};
    s.toonSideColor = Vec4{unit(s.toonSideColor.x, 0.6f), unit(s.toonSideColor.y, 0.2f), unit(s.toonSideColor.z, 0.3f), 1.0f};
    s.helixRadius = range(s.helixRadius, .25f, 24.f, 2.25f);
    s.helixTurns = range(s.helixTurns, .25f, 8.f, 1.5f);
    s.helixPitch = range(s.helixPitch, -12.f, 12.f, 1.1f);
    s.helixPhase = range(s.helixPhase, -360.f, 360.f, 0.f);
    s.tubeRadius = range(s.tubeRadius, .008f, .25f, .045f);
}

Vec4 text3d_cartoon_side_color(Vec4 front) noexcept {
    // HSV: o mesmo matiz, valor × 0,72 e saturação puxada 40 % para o máximo —
    // o rosa vira vermelho-rosado, o ciano vira petróleo (a lateral do cartoon).
    auto clamp01 = [](f32 v) { return std::isfinite(v) ? std::clamp(v, 0.0f, 1.0f) : 0.0f; };
    const f32 r = clamp01(front.x), g = clamp01(front.y), b = clamp01(front.z);
    const f32 mx = std::max({r, g, b}), mn = std::min({r, g, b}), d = mx - mn;
    f32 h = 0.0f;
    if (d > 1e-6f) {
        if (mx == r) h = std::fmod((g - b) / d + 6.0f, 6.0f);
        else if (mx == g) h = (b - r) / d + 2.0f;
        else h = (r - g) / d + 4.0f;
    }
    const f32 s0 = mx > 1e-6f ? d / mx : 0.0f;
    // Cinza continua cinza (sem matiz para saturar).
    const f32 s = d > 1e-6f ? s0 + (1.0f - s0) * 0.4f : 0.0f;
    const f32 v = mx * 0.72f;
    const f32 c = v * s, x = c * (1.0f - std::fabs(std::fmod(h, 2.0f) - 1.0f)), m = v - c;
    f32 rr = 0, gg = 0, bb = 0;
    switch (static_cast<int>(h) % 6) {
        case 0: rr = c; gg = x; break;
        case 1: rr = x; gg = c; break;
        case 2: gg = c; bb = x; break;
        case 3: gg = x; bb = c; break;
        case 4: rr = x; bb = c; break;
        default: rr = c; bb = x; break;
    }
    return Vec4{rr + m, gg + m, bb + m, 1.0f};
}

std::shared_ptr<const text::Font> text3d_font(const Text3DSpec& spec) {
    TextData t;
    t.fontPath = spec.fontPath;
    return text::FontManager::instance().font_for(t);
}

// -----------------------------------------------------------------------------
// Ear clipping com furos
// -----------------------------------------------------------------------------
namespace {

struct ENode {
    u32 i;
    f64 x, y;
    ENode* prev = nullptr;
    ENode* next = nullptr;
    bool steiner = false;
};

class Earcut {
public:
    std::vector<u32>& tris;
    explicit Earcut(std::vector<u32>& out) : tris(out) {}

    ENode* ring(const std::vector<Vec2>& pts, u32 base, bool clockwise) {
        f64 sum = 0;
        for (usize i = 0, j = pts.size() - 1; i < pts.size(); j = i++)
            sum += (static_cast<f64>(pts[j].x) - pts[i].x) * (static_cast<f64>(pts[i].y) + pts[j].y);
        ENode* last = nullptr;
        if (clockwise == (sum > 0)) {
            for (usize i = 0; i < pts.size(); ++i) last = insert(base + static_cast<u32>(i), pts[i], last);
        } else {
            for (usize i = pts.size(); i-- > 0;) last = insert(base + static_cast<u32>(i), pts[i], last);
        }
        if (last && equals(last, last->next)) {
            remove(last);
            last = last->next;
        }
        return last;
    }

    ENode* eliminate_holes(const std::vector<ENode*>& holes, ENode* outer) {
        std::vector<ENode*> queue;
        for (ENode* h : holes) {
            if (!h) continue;
            if (h == h->next) h->steiner = true;
            queue.push_back(leftmost(h));
        }
        std::sort(queue.begin(), queue.end(), [](const ENode* a, const ENode* b) { return a->x < b->x || (a->x == b->x && a->y < b->y); });
        for (ENode* h : queue) outer = eliminate_hole(h, outer);
        return outer;
    }

    void run(ENode* ear, int pass) {
        if (!ear) return;
        ENode* stop = ear;
        while (ear->prev != ear->next) {
            ENode* prev = ear->prev;
            ENode* next = ear->next;
            if (is_ear(ear)) {
                tris.push_back(prev->i);
                tris.push_back(ear->i);
                tris.push_back(next->i);
                remove(ear);
                ear = next->next;
                stop = next->next;
                continue;
            }
            ear = next;
            if (ear == stop) {
                if (pass == 0) run(filter(ear), 1);
                else if (pass == 1) run(cure_local_intersections(filter(ear)), 2);
                else split(ear);
                break;
            }
        }
    }

    ENode* filter(ENode* start, ENode* end = nullptr) {
        if (!start) return start;
        if (!end) end = start;
        ENode* p = start;
        bool again;
        do {
            again = false;
            if (!p->steiner && (equals(p, p->next) || area(p->prev, p, p->next) == 0)) {
                remove(p);
                p = end = p->prev;
                if (p == p->next) break;
                again = true;
            } else {
                p = p->next;
            }
        } while (again || p != end);
        return end;
    }

private:
    std::deque<ENode> pool_;

    ENode* insert(u32 i, Vec2 v, ENode* last) {
        pool_.push_back(ENode{i, v.x, v.y});
        ENode* p = &pool_.back();
        if (!last) {
            p->prev = p;
            p->next = p;
        } else {
            p->next = last->next;
            p->prev = last;
            last->next->prev = p;
            last->next = p;
        }
        return p;
    }
    static void remove(ENode* p) {
        p->next->prev = p->prev;
        p->prev->next = p->next;
    }
    static f64 area(const ENode* p, const ENode* q, const ENode* r) {
        return (q->y - p->y) * (r->x - q->x) - (q->x - p->x) * (r->y - q->y);
    }
    static bool equals(const ENode* a, const ENode* b) { return a->x == b->x && a->y == b->y; }
    static bool in_triangle(f64 ax, f64 ay, f64 bx, f64 by, f64 cx, f64 cy, f64 px, f64 py) {
        return (cx - px) * (ay - py) >= (ax - px) * (cy - py) && (ax - px) * (by - py) >= (bx - px) * (ay - py)
            && (bx - px) * (cy - py) >= (cx - px) * (by - py);
    }
    static int sign(f64 v) { return (v > 0) - (v < 0); }
    static bool on_segment(const ENode* p, const ENode* q, const ENode* r) {
        return q->x <= std::max(p->x, r->x) && q->x >= std::min(p->x, r->x) && q->y <= std::max(p->y, r->y)
            && q->y >= std::min(p->y, r->y);
    }
    static bool intersects(const ENode* p1, const ENode* q1, const ENode* p2, const ENode* q2) {
        const int o1 = sign(area(p1, q1, p2)), o2 = sign(area(p1, q1, q2));
        const int o3 = sign(area(p2, q2, p1)), o4 = sign(area(p2, q2, q1));
        if (o1 != o2 && o3 != o4) return true;
        if (o1 == 0 && on_segment(p1, p2, q1)) return true;
        if (o2 == 0 && on_segment(p1, q2, q1)) return true;
        if (o3 == 0 && on_segment(p2, p1, q2)) return true;
        if (o4 == 0 && on_segment(p2, q1, q2)) return true;
        return false;
    }
    static bool locally_inside(const ENode* a, const ENode* b) {
        return area(a->prev, a, a->next) < 0 ? area(a, b, a->next) >= 0 && area(a, a->prev, b) >= 0
                                             : area(a, b, a->prev) < 0 || area(a, a->next, b) < 0;
    }
    static bool middle_inside(const ENode* a, const ENode* b) {
        const ENode* p = a;
        bool inside = false;
        const f64 px = (a->x + b->x) / 2, py = (a->y + b->y) / 2;
        do {
            if (((p->y > py) != (p->next->y > py)) && p->next->y != p->y
                && (px < (p->next->x - p->x) * (py - p->y) / (p->next->y - p->y) + p->x))
                inside = !inside;
            p = p->next;
        } while (p != a);
        return inside;
    }
    static bool intersects_polygon(const ENode* a, const ENode* b) {
        const ENode* p = a;
        do {
            if (p->i != a->i && p->next->i != a->i && p->i != b->i && p->next->i != b->i && intersects(p, p->next, a, b)) return true;
            p = p->next;
        } while (p != a);
        return false;
    }
    static bool valid_diagonal(const ENode* a, const ENode* b) {
        return a->next->i != b->i && a->prev->i != b->i && !intersects_polygon(a, b)
            && ((locally_inside(a, b) && locally_inside(b, a) && middle_inside(a, b)
                 && (area(a->prev, a, b->prev) != 0 || area(a, b->prev, b) != 0))
                || (equals(a, b) && area(a->prev, a, a->next) > 0 && area(b->prev, b, b->next) > 0));
    }
    static ENode* leftmost(ENode* start) {
        ENode* p = start;
        ENode* l = start;
        do {
            if (p->x < l->x || (p->x == l->x && p->y < l->y)) l = p;
            p = p->next;
        } while (p != start);
        return l;
    }
    static bool sector_contains_sector(const ENode* m, const ENode* p) {
        return area(m->prev, m, p->prev) < 0 && area(p->next, m, m->next) < 0;
    }

    bool is_ear(const ENode* ear) const {
        const ENode* a = ear->prev;
        const ENode* b = ear;
        const ENode* c = ear->next;
        if (area(a, b, c) >= 0) return false;
        for (const ENode* p = c->next; p != a; p = p->next) {
            if (!(p->x == a->x && p->y == a->y) && in_triangle(a->x, a->y, b->x, b->y, c->x, c->y, p->x, p->y)
                && area(p->prev, p, p->next) >= 0)
                return false;
        }
        return true;
    }

    ENode* split_polygon(ENode* a, ENode* b) {
        pool_.push_back(ENode{a->i, a->x, a->y});
        ENode* a2 = &pool_.back();
        pool_.push_back(ENode{b->i, b->x, b->y});
        ENode* b2 = &pool_.back();
        ENode* an = a->next;
        ENode* bp = b->prev;
        a->next = b;
        b->prev = a;
        a2->next = an;
        an->prev = a2;
        b2->next = a2;
        a2->prev = b2;
        bp->next = b2;
        b2->prev = bp;
        return b2;
    }

    ENode* cure_local_intersections(ENode* start) {
        ENode* p = start;
        do {
            ENode* a = p->prev;
            ENode* b = p->next->next;
            if (!equals(a, b) && intersects(a, p, p->next, b) && locally_inside(a, b) && locally_inside(b, a)) {
                tris.push_back(a->i);
                tris.push_back(p->i);
                tris.push_back(b->i);
                remove(p);
                remove(p->next);
                p = start = b;
            }
            p = p->next;
        } while (p != start);
        return filter(p);
    }

    void split(ENode* start) {
        ENode* a = start;
        do {
            ENode* b = a->next->next;
            while (b != a->prev) {
                if (a->i != b->i && valid_diagonal(a, b)) {
                    ENode* c = split_polygon(a, b);
                    a = filter(a, a->next);
                    c = filter(c, c->next);
                    run(a, 0);
                    run(c, 0);
                    return;
                }
                b = b->next;
            }
            a = a->next;
        } while (a != start);
    }

    ENode* find_bridge(ENode* hole, ENode* outer) {
        ENode* p = outer;
        const f64 hx = hole->x, hy = hole->y;
        f64 qx = -1e300;
        ENode* m = nullptr;
        do {
            if (hy <= p->y && hy >= p->next->y && p->next->y != p->y) {
                const f64 x = p->x + (hy - p->y) * (p->next->x - p->x) / (p->next->y - p->y);
                if (x <= hx && x > qx) {
                    qx = x;
                    m = p->x < p->next->x ? p : p->next;
                    if (x == hx) return m;
                }
            }
            p = p->next;
        } while (p != outer);
        if (!m) return nullptr;
        ENode* stop = m;
        const f64 mx = m->x, my = m->y;
        f64 tanMin = 1e300;
        p = m;
        do {
            if (hx >= p->x && p->x >= mx && hx != p->x
                && in_triangle(hy < my ? hx : qx, hy, mx, my, hy < my ? qx : hx, hy, p->x, p->y)) {
                const f64 tan = std::fabs(hy - p->y) / (hx - p->x);
                if (locally_inside(p, hole)
                    && (tan < tanMin || (tan == tanMin && (p->x > m->x || (p->x == m->x && sector_contains_sector(m, p)))))) {
                    m = p;
                    tanMin = tan;
                }
            }
            p = p->next;
        } while (p != stop);
        return m;
    }

    ENode* eliminate_hole(ENode* hole, ENode* outer) {
        ENode* bridge = find_bridge(hole, outer);
        if (!bridge) return outer;
        ENode* reverse = split_polygon(bridge, hole);
        filter(reverse, reverse->next);
        return filter(bridge, bridge->next);
    }
};

f64 signed_area(const std::vector<Vec2>& c) {   // > 0 = anti-horário (Y para cima)
    f64 a = 0;
    for (usize i = 0, j = c.size() - 1; i < c.size(); j = i++)
        a += static_cast<f64>(c[j].x) * c[i].y - static_cast<f64>(c[i].x) * c[j].y;
    return a * 0.5;
}

bool point_in(const std::vector<Vec2>& c, Vec2 p) {
    bool in = false;
    for (usize i = 0, j = c.size() - 1; i < c.size(); j = i++) {
        if (((c[i].y > p.y) != (c[j].y > p.y)) && (p.x < (c[j].x - c[i].x) * (p.y - c[i].y) / (c[j].y - c[i].y) + c[i].x)) in = !in;
    }
    return in;
}

f32 srgb_to_linear(f32 c) { return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f); }

} // namespace

bool triangulate_polygon(const std::vector<std::vector<Vec2>>& rings, std::vector<u32>& out) {
    if (rings.empty() || rings[0].size() < 3) return false;
    const usize before = out.size();
    Earcut e(out);
    u32 base = static_cast<u32>(rings[0].size());
    ENode* outer = e.ring(rings[0], 0, true);
    if (!outer || outer->next == outer->prev) return false;
    std::vector<ENode*> holes;
    for (usize r = 1; r < rings.size(); ++r) {
        if (rings[r].size() >= 3) holes.push_back(e.ring(rings[r], base, false));
        base += static_cast<u32>(rings[r].size());
    }
    if (!holes.empty()) outer = e.eliminate_holes(holes, outer);
    e.run(outer, 0);
    std::vector<Vec2> flat;
    f64 expected = 0;
    for (usize r = 0; r < rings.size(); ++r) {
        expected += (r == 0 ? 1 : -1) * std::fabs(signed_area(rings[r]));
        flat.insert(flat.end(), rings[r].begin(), rings[r].end());
    }
    f64 covered = 0;
    for (usize t = before; t + 2 < out.size(); t += 3) {
        const Vec2 a = flat[out[t]], b = flat[out[t + 1]], c = flat[out[t + 2]];
        covered += std::fabs((f64(b.x) - a.x) * (f64(c.y) - a.y) - (f64(b.y) - a.y) * (f64(c.x) - a.x)) * .5;
    }
    // A few triangles are not a completed cap. A failed bevel offset retries
    // at a smaller width instead of accepting a broken glyph with missing faces.
    if (out.size() == before || expected <= 0 || std::fabs(covered - expected) > std::max(1e-10, expected * 1e-3)) {
        out.resize(before); return false;
    }
    return true;
}

// -----------------------------------------------------------------------------
// Recuo do contorno (a base do chanfro)
//
// O recuo é POR VÉRTICE pela bissetriz: cada anel do chanfro tem exatamente os
// mesmos vértices do contorno, então os quadriláteros entre dois anéis sempre
// casam. O que garante que o anel não se auto-intersecta é o TETO calculado em
// `contour_offset_limit` — nenhuma aresta pode encurtar até virar do avesso.
// -----------------------------------------------------------------------------
namespace {

constexpr f32 kMiterLimit = 3.0f;   ///< quina aguda: além disto o vértice é cortado

/// Deslocamento UNITÁRIO do vértice (bissetriz × limite de mitra). Com ele o
/// anel de recuo `a` é `p + o * a` — e o teto do recuo sai de graça.
Vec2 miter_offset(const std::vector<Vec2>& c, usize i) {
    const usize n = c.size();
    const Vec2 p = c[i];
    Vec2 d0{p.x - c[(i + n - 1) % n].x, p.y - c[(i + n - 1) % n].y};
    Vec2 d1{c[(i + 1) % n].x - p.x, c[(i + 1) % n].y - p.y};
    const f32 l0 = std::sqrt(d0.x * d0.x + d0.y * d0.y);
    const f32 l1 = std::sqrt(d1.x * d1.x + d1.y * d1.y);
    if (l0 < 1e-9f || l1 < 1e-9f) return Vec2{0, 0};
    d0.x /= l0; d0.y /= l0;
    d1.x /= l1; d1.y /= l1;
    // Normal ESQUERDA = lado do material (borda anti-horária, furo horário).
    const Vec2 n0{-d0.y, d0.x};
    const Vec2 n1{-d1.y, d1.x};
    Vec2 m{n0.x + n1.x, n0.y + n1.y};
    const f32 lm = std::sqrt(m.x * m.x + m.y * m.y);
    if (lm < 1e-5f) return n0;                  // espeto de 180°: segue a aresta que chega
    m.x /= lm; m.y /= lm;
    const f32 cosHalf = m.x * n0.x + m.y * n0.y;
    const f32 scale = cosHalf < 1.0f / kMiterLimit ? kMiterLimit : 1.0f / cosHalf;
    return Vec2{m.x * scale, m.y * scale};
}

} // namespace

f32 contour_offset_limit(const std::vector<Vec2>& c) {
    const usize n = c.size();
    if (n < 3) return 0.0f;
    f32 lim = 1e3f;
    for (usize i = 0; i < n; ++i) {
        const Vec2 a = c[i], b = c[(i + 1) % n];
        const Vec2 e{b.x - a.x, b.y - a.y};
        const f32 L = std::sqrt(e.x * e.x + e.y * e.y);
        if (L < 1e-9f) continue;
        const Vec2 ex{e.x / L, e.y / L};
        const Vec2 o0 = miter_offset(c, i), o1 = miter_offset(c, (i + 1) % n);
        // aresta recuada = e + a*(o1 - o0); ela vira do avesso se isto chegar a zero.
        const f32 k = (o1.x - o0.x) * ex.x + (o1.y - o0.y) * ex.y;
        if (k < -1e-9f) lim = std::min(lim, L / -k);
    }
    return lim;
}

bool offset_contour(const std::vector<Vec2>& contour, f32 amount, std::vector<Vec2>& out) {
    const usize n = contour.size();
    if (n < 3) return false;
    if (amount <= 1e-6f) {
        out = contour;
        return true;
    }
    out.resize(n);
    for (usize i = 0; i < n; ++i) {
        const Vec2 o = miter_offset(contour, i);
        out[i] = Vec2{contour[i].x + o.x * amount, contour[i].y + o.y * amount};
    }
    for (usize i = 0; i < n; ++i) {
        const Vec2 a = contour[i], b = contour[(i + 1) % n];
        const Vec2 p = out[i], q = out[(i + 1) % n];
        if ((b.x - a.x) * (q.x - p.x) + (b.y - a.y) * (q.y - p.y) <= 0.0f) { out.clear(); return false; }
    }
    const f64 a0 = signed_area(contour), a1 = signed_area(out);
    if (a0 == 0.0 || a1 == 0.0 || (a0 > 0) != (a1 > 0)) { out.clear(); return false; }
    return true;
}

// -----------------------------------------------------------------------------
// Malha
//
//  Regiões (cada uma com normais próprias, por isso não compartilham vértice):
//
//    TAMPA     frente em +z, fundo em −z, polígono recuado (o do chanfro)
//    PAREDE    a silhueta original, de −z0 a +z0
//    CHANFRO   o anel entre a silhueta e a tampa, em cada ponta
//
//  Sem chanfro, z0 = zf e a tampa é o próprio contorno. Com chanfro, a silhueta
//  fica em ±z0 e a tampa recua `bevelWidth` — a geometria muda de verdade.
// -----------------------------------------------------------------------------

namespace {

/// Um pedaço da malha com normais e UV próprios.
struct Chunk {
    std::vector<Vec3> positions;
    std::vector<Vec3> normals;
    std::vector<Vec2> uv0;
    std::vector<Vec4> tangents;
    std::vector<u32>  indices;

    u32 push(Vec3 p, Vec3 n, Vec2 uv) {
        positions.push_back(p);
        normals.push_back(n);
        uv0.push_back(uv);
        return static_cast<u32>(positions.size() - 1);
    }
    [[nodiscard]] bool empty() const noexcept { return indices.empty(); }
};

/// A geometria do texto inteiro, sem material — é isto que o cache guarda.
struct TextMesh {
    Chunk caps, walls, bevels;
    Chunk backs;   ///< só com GroupInput::splitBack; senão o fundo fica em `caps`
};

struct BevelRing {
    f32 away, rise;
    f32 slopeAway, slopeRise;
};

/// The convex curved profile joins the side at t=0 and the front at t=1.
/// The analytic slope keeps rounded reflections continuous at both joins.
BevelRing bevel_profile(f32 t, f32 roundness) {
    constexpr f32 kHalfPi = 1.5707963267948966f;
    const f32 r = std::clamp(roundness, 0.0f, 1.0f);
    const f32 s = std::sin(t * kHalfPi);
    const f32 c = std::max(0.0f, std::cos(t * kHalfPi));
    return {lerpf(t, 1.0f - c, r), lerpf(t, s, r),
            lerpf(1.0f, kHalfPi * s, r), lerpf(1.0f, kHalfPi * c, r)};
}

/// Tangentes a partir das UV (acumulação de Lengyel), ortonormalizadas contra a
/// normal, com o sinal da bitangente em w. Sem UV utilizável fica vazio.
void compute_tangents(Chunk& c) {
    const usize vc = c.positions.size();
    c.tangents.clear();
    if (vc == 0 || c.uv0.size() != vc || c.indices.size() < 3) return;
    std::vector<Vec3> tan(vc), bit(vc);
    for (usize t = 0; t + 2 < c.indices.size(); t += 3) {
        const u32 i0 = c.indices[t], i1 = c.indices[t + 1], i2 = c.indices[t + 2];
        const Vec3 p0 = c.positions[i0], p1 = c.positions[i1], p2 = c.positions[i2];
        const Vec2 w0 = c.uv0[i0], w1 = c.uv0[i1], w2 = c.uv0[i2];
        const Vec3 e1 = p1 - p0, e2 = p2 - p0;
        const f32 du1 = w1.x - w0.x, dv1 = w1.y - w0.y, du2 = w2.x - w0.x, dv2 = w2.y - w0.y;
        const f32 det = du1 * dv2 - du2 * dv1;
        if (std::fabs(det) < 1e-12f) continue;
        const f32 r = 1.0f / det;
        const Vec3 tv{(e1.x * dv2 - e2.x * dv1) * r, (e1.y * dv2 - e2.y * dv1) * r, (e1.z * dv2 - e2.z * dv1) * r};
        const Vec3 bv{(e2.x * du1 - e1.x * du2) * r, (e2.y * du1 - e1.y * du2) * r, (e2.z * du1 - e1.z * du2) * r};
        for (u32 i : {i0, i1, i2}) { tan[i] = tan[i] + tv; bit[i] = bit[i] + bv; }
    }
    c.tangents.resize(vc);
    for (usize i = 0; i < vc; ++i) {
        const Vec3 n = c.normals[i].normalized();
        Vec3 t = tan[i];
        t = t - n * t.dot(n);                        // Gram-Schmidt
        if (t.length() < 1e-5f) t = std::fabs(n.z) < 0.9f ? Vec3{0, 0, 1}.cross(n) : Vec3{1, 0, 0}.cross(n);
        t = t.normalized();
        c.tangents[i] = Vec4{t.x, t.y, t.z, n.cross(t).dot(bit[i]) < 0.0f ? -1.0f : 1.0f};
    }
}

/// Normais externas de cada aresta do contorno — (dy, −dx)/|d|, que para uma
/// borda anti-horária (e para um furo horário) aponta para fora do material.
void edge_normals(const std::vector<Vec2>& c, std::vector<Vec3>& out) {
    const usize m = c.size();
    out.assign(m, Vec3{0, 0, 0});
    for (usize i = 0; i < m; ++i) {
        const Vec2 d = c[(i + 1) % m] - c[i];
        const f32 len = d.length();
        if (len > 1e-9f) out[i] = Vec3{d.y / len, -d.x / len, 0.0f};
    }
}

/// Normal externa de uma das pontas da aresta `edge`, olhando para a aresta
/// vizinha `other`: nas curvas (ângulo menor que 35° entre as duas) é a média,
/// que é o que dá o sombreamento liso do "O"; nas quinas é a normal da PRÓPRIA
/// aresta — os dois lados da quina ficam com a mesma normal e a aresta sai
/// viva, como no "T" e no "E". Devolver a média numa quina (ou a normal da
/// aresta vizinha) deixaria a normal de um lado contra a do outro e a face
/// pareceria virada.
Vec3 edge_end_normal(const std::vector<Vec3>& edgeNormal, usize edge, usize other) {
    constexpr f32 kSmoothCos = 0.8191520442889918f;   // cos(35°)
    const Vec3 a = edgeNormal[edge], b = edgeNormal[other];
    if (a.x * b.x + a.y * b.y >= kSmoothCos) {
        const Vec3 s{a.x + b.x, a.y + b.y, 0.0f};
        if (s.length() > 1e-6f) return s.normalized();
    }
    return a;
}

/// Normal de um anel do chanfro. Da superfície P(t, s) = C(s) + esq(s)·a(t) + Z·z(t):
///   N ∝ ( fora·z'(t) , a'(t) )
Vec3 bevel_normal(Vec3 outward, f32 slopeAway, f32 slopeRise) {
    if (slopeRise == 0.0f) return Vec3{0.0f, 0.0f, 1.0f};
    if (slopeAway == 0.0f) return outward;
    const Vec3 n{outward.x * slopeRise, outward.y * slopeRise, slopeAway};
    return n.length() > 1e-6f ? n.normalized() : outward;
}

struct GroupInput {
    const std::vector<std::vector<Vec2>>* cs = nullptr;
    const std::vector<std::vector<u32>>* holesOf = nullptr;
    bool splitBack = false;   ///< fundo em material próprio (Imagem 3D)
};

/// Emite um grupo (uma borda e os furos dela) em `out`. Devolve falso quando o
/// recuo pedido não cabe no traço — o chamador tenta de novo com menos chanfro.
bool emit_group(TextMesh& out, const GroupInput& in, usize outer, f32 zf, f32 zb, f32 depth, f32 width, u32 segs,
                f32 bevelDepth, f32 roundness, Vec2 uvMin, Vec2 uvSize) {
    const std::vector<std::vector<Vec2>>& cs = *in.cs;
    const bool bev = segs > 0 && width > 1e-5f;
    const f32 bd = bev ? std::min(bevelDepth, depth * 0.45f) : 0.0f;
    const f32 z0 = bev ? zf - bd : zf;

    std::vector<usize> group{outer};
    for (u32 h : (*in.holesOf)[outer]) group.push_back(h);

    // Each contour shares the same profile. Retain its endpoints exactly.
    const u32 nk = bev ? segs + 1 : 1;
    std::vector<BevelRing> profile;
    if (bev) {
        profile.reserve(nk);
        for (u32 k = 0; k < nk; ++k)
            profile.push_back(bevel_profile(static_cast<f32>(k) / static_cast<f32>(segs), roundness));
    }

    // Anéis do recuo: `rings[gi][k]`. k = 0 é a silhueta, k = segs é a tampa.
    std::vector<std::vector<std::vector<Vec2>>> rings(group.size());
    for (usize gi = 0; gi < group.size(); ++gi) {
        const std::vector<Vec2>& c = cs[group[gi]];
        rings[gi].resize(nk);
        for (u32 k = 0; k < nk; ++k) {
            if (!bev || k == 0) { rings[gi][k] = c; continue; }
            if (!offset_contour(c, width * profile[k].away, rings[gi][k])) return false;
        }
    }

    // --- tampas: frente em +zf (olhando +z) e fundo em −zf ------------------
    std::vector<std::vector<Vec2>> capRings(group.size());
    for (usize gi = 0; gi < group.size(); ++gi) capRings[gi] = rings[gi].back();
    std::vector<u32> idx;
    if (!triangulate_polygon(capRings, idx)) return false;
    std::vector<Vec2> flat;
    for (const auto& r : capRings) flat.insert(flat.end(), r.begin(), r.end());
    const u32 capF = static_cast<u32>(out.caps.positions.size());
    for (Vec2 p : flat)
        out.caps.push(Vec3{p.x, p.y, zf}, Vec3{0, 0, 1}, Vec2{(p.x - uvMin.x) / uvSize.x, (p.y - uvMin.y) / uvSize.y});
    // O fundo é a leitura espelhada da frente — é o que se vê ao olhar a letra
    // por trás, e mantém o triedro (tangente, bitangente, normal) coerente.
    Chunk& backChunk = in.splitBack ? out.backs : out.caps;
    const u32 capB = static_cast<u32>(backChunk.positions.size());
    for (Vec2 p : flat)
        backChunk.push(Vec3{p.x, p.y, zb}, Vec3{0, 0, -1},
                       Vec2{1.0f - (p.x - uvMin.x) / uvSize.x, (p.y - uvMin.y) / uvSize.y});
    for (usize t = 0; t + 2 < idx.size(); t += 3) {
        u32 a = idx[t], b = idx[t + 1], c = idx[t + 2];
        const Vec2 A = flat[a], B = flat[b], C = flat[c];
        if ((B.x - A.x) * (C.y - A.y) - (B.y - A.y) * (C.x - A.x) < 0) std::swap(b, c);   // anti-horário = frente
        if (in.splitBack) {
            out.caps.indices.insert(out.caps.indices.end(), {capF + a, capF + b, capF + c});
            out.backs.indices.insert(out.backs.indices.end(), {capB + a, capB + c, capB + b});
        } else {
            out.caps.indices.insert(out.caps.indices.end(), {capF + a, capF + b, capF + c, capB + a, capB + c, capB + b});
        }
    }

    // --- paredes e chanfro, contorno a contorno ----------------------------
    for (usize gi = 0; gi < group.size(); ++gi) {
        const std::vector<Vec2>& c = cs[group[gi]];
        const usize m = c.size();
        if (m < 3) continue;
        std::vector<Vec3> en;
        edge_normals(c, en);
        f32 perim = 0.0f;
        for (usize i = 0; i < m; ++i) perim += (c[(i + 1) % m] - c[i]).length();
        if (perim < 1e-6f) continue;

        std::vector<f32> u(m);
        f32 arc = 0.0f;
        for (usize i = 0; i < m; ++i) {
            u[i] = arc / perim;
            arc += (c[(i + 1) % m] - c[i]).length();
        }

        // Parede: a silhueta original, de −z0 a +z0, normal horizontal. Com
        // profundidade 0 (texto chapado) ela teria área nula: nenhum triângulo
        // degenerado vai para a GPU — só as duas tampas.
        for (usize i = 0; z0 > 1e-7f && i < m; ++i) {
            if (en[i].length_sq() == 0.0f) continue;
            const usize j = (i + 1) % m;
            if (en[j].length_sq() == 0.0f) continue;
            const Vec2 p0 = c[i], p1 = c[j];
            const Vec3 n0 = edge_end_normal(en, i, (i + m - 1) % m), n1 = edge_end_normal(en, i, j);
            const u32 a0 = out.walls.push(Vec3{p0.x, p0.y, z0}, n0, Vec2{u[i], 1.0f});
            const u32 a1 = out.walls.push(Vec3{p1.x, p1.y, z0}, n1, Vec2{u[j], 1.0f});
            const u32 b0 = out.walls.push(Vec3{p0.x, p0.y, -z0}, n0, Vec2{u[i], 0.0f});
            const u32 b1 = out.walls.push(Vec3{p1.x, p1.y, -z0}, n1, Vec2{u[j], 0.0f});
            out.walls.indices.insert(out.walls.indices.end(), {a0, b0, a1, a1, b0, b1});
        }
        if (!bev) continue;

        // Chanfro: frente de z0 a zf e fundo espelhado. Os anéis mantêm UV
        // e materiais próprios, com normais unidas ao chegar ao filete redondo.
        for (u32 k = 0; k + 1 < nk; ++k) {
            const BevelRing& ring0 = profile[k];
            const BevelRing& ring1 = profile[k + 1];
            const f32 A0 = width * ring0.slopeAway, B0 = bd * ring0.slopeRise;
            const f32 A1 = width * ring1.slopeAway, B1 = bd * ring1.slopeRise;
            const f32 t0 = static_cast<f32>(k) / static_cast<f32>(segs);
            const f32 t1 = static_cast<f32>(k + 1) / static_cast<f32>(segs);
            const f32 zk0 = z0 + bd * ring0.rise, zk1 = z0 + bd * ring1.rise;
            for (usize i = 0; i < m; ++i) {
                const usize j = (i + 1) % m;
                if (en[i].length_sq() == 0.0f || en[j].length_sq() == 0.0f) continue;
                const Vec3 d0 = edge_end_normal(en, i, (i + m - 1) % m), d1 = edge_end_normal(en, i, j);
                const Vec2 p = rings[gi][k][i], q = rings[gi][k][j];
                const Vec2 p1 = rings[gi][k + 1][i], q1 = rings[gi][k + 1][j];
                const Vec3 np0 = bevel_normal(d0, A0, B0), nq0 = bevel_normal(d1, A0, B0);
                const Vec3 np1 = bevel_normal(d0, A1, B1), nq1 = bevel_normal(d1, A1, B1);
                const u32 fp0 = out.bevels.push(Vec3{p.x, p.y, zk0}, np0, Vec2{u[i], 1.0f - t0});
                const u32 fq0 = out.bevels.push(Vec3{q.x, q.y, zk0}, nq0, Vec2{u[j], 1.0f - t0});
                const u32 fp1 = out.bevels.push(Vec3{p1.x, p1.y, zk1}, np1, Vec2{u[i], 1.0f - t1});
                const u32 fq1 = out.bevels.push(Vec3{q1.x, q1.y, zk1}, nq1, Vec2{u[j], 1.0f - t1});
                out.bevels.indices.insert(out.bevels.indices.end(), {fp0, fq0, fp1, fq0, fq1, fp1});
                const u32 bp0 = out.bevels.push(Vec3{p.x, p.y, -zk0}, Vec3{np0.x, np0.y, -np0.z}, Vec2{u[i], t0});
                const u32 bq0 = out.bevels.push(Vec3{q.x, q.y, -zk0}, Vec3{nq0.x, nq0.y, -nq0.z}, Vec2{u[j], t0});
                const u32 bp1 = out.bevels.push(Vec3{p1.x, p1.y, -zk1}, Vec3{np1.x, np1.y, -np1.z}, Vec2{u[i], t1});
                const u32 bq1 = out.bevels.push(Vec3{q1.x, q1.y, -zk1}, Vec3{nq1.x, nq1.y, -nq1.z}, Vec2{u[j], t1});
                out.bevels.indices.insert(out.bevels.indices.end(), {bp0, bp1, bq0, bq0, bp1, bq1});
            }
        }
    }
    return true;
}

/// Teto do chanfro, como fração do recuo que o traço comporta. 1.0 seria o
/// limite exato (as arestas recuadas se encontram) — perto demais: num traço
/// fino a tampa vira uma tira. 0.6 deixa o traço ainda legível e o chanfro
/// visível.
constexpr f32 kBevelLimit = 0.6f;

/// Gera a geometria. `detail` sai preenchido quando não há malha.
/// Do contorno à malha, sem saber de onde ele veio. `cs`: Y para cima; contornos de
/// donos diferentes não se aninham. Reorienta os anéis (borda anti-horária, furo horário).
struct ContourMeshParams {
    f32 depth = 0.25f;
    bool bevel = false;
    u32 bevelSegments = 3;
    f32 bevelWidth = 0.02f, bevelDepth = 0.02f, bevelRoundness = 1.0f;
    bool explicitUv = false;   ///< senão, as UVs da tampa cobrem a caixa dos contornos
    Vec2 uvMin{0.0f, 0.0f}, uvSize{1.0f, 1.0f};
    bool splitBack = false;
};

std::shared_ptr<const TextMesh> mesh_from_contours(std::vector<std::vector<Vec2>>& cs, const std::vector<u32>& owners, const ContourMeshParams& spec, std::string& detail) {
    const usize n = cs.size();
    std::vector<f64> areas(n);
    std::vector<u32> depth(n, 0);
    for (usize i = 0; i < n; ++i) areas[i] = signed_area(cs[i]);
    for (usize i = 0; i < n; ++i)
        for (usize j = 0; j < n; ++j)
            // Kerning, combining marks and cursive fonts can overlap glyphs.
            // A neighbouring glyph must never turn a letter into a hole.
            if (i != j && owners[i] == owners[j] && std::fabs(areas[j]) > std::fabs(areas[i]) && point_in(cs[j], cs[i][0])) ++depth[i];

    // Orientação normalizada: borda anti-horária, furo horário. Com ela a
    // normal da aresta (dy, −dx) sai sempre para fora do material, e o recuo
    // pela bissetriz esquerda sempre entra no material.
    for (usize i = 0; i < n; ++i) {
        const bool hole = depth[i] & 1u;
        if ((areas[i] > 0) == hole) std::reverse(cs[i].begin(), cs[i].end());
    }

    // Cada furo vai para a borda de menor área que o contém.
    std::vector<std::vector<u32>> holesOf(n);
    for (usize h = 0; h < n; ++h) {
        if (!(depth[h] & 1u)) continue;
        usize best = n;
        for (usize k = 0; k < n; ++k) {
            if (owners[k] != owners[h] || (depth[k] & 1u) || depth[k] + 1 != depth[h] || !point_in(cs[k], cs[h][0])) continue;
            if (best == n || std::fabs(areas[k]) < std::fabs(areas[best])) best = k;
        }
        if (best != n) holesOf[best].push_back(static_cast<u32>(h));
    }

    // Caixa do texto: as UV planas da tampa, e a checagem de degenerado.
    Vec2 lo{1e30f, 1e30f}, hi{-1e30f, -1e30f};
    for (const auto& c : cs)
        for (Vec2 p : c) {
            lo.x = std::min(lo.x, p.x); lo.y = std::min(lo.y, p.y);
            hi.x = std::max(hi.x, p.x); hi.y = std::max(hi.y, p.y);
        }
    if (n == 0 || lo.x > hi.x) {
        detail = "texto sem letras visiveis";
        return nullptr;
    }
    const Vec2 uvSize{std::max(hi.x - lo.x, 1e-6f), std::max(hi.y - lo.y, 1e-6f)};
    const Vec2 uvMin = spec.explicitUv ? spec.uvMin : lo, uvExtent = spec.explicitUv ? spec.uvSize : uvSize;

    const f32 d = std::max(0.0f, spec.depth);
    const f32 zf = d * 0.5f, zb = -d * 0.5f;
    const bool wantBevel = spec.bevel && d > 1e-4f;
    const u32 segs = wantBevel ? std::clamp(spec.bevelSegments, 1u, 8u) : 0u;

    GroupInput in;
    in.cs = &cs;
    in.holesOf = &holesOf;
    in.splitBack = spec.splitBack;

    auto merge = [](TextMesh& dst, TextMesh& src) {
        auto move = [](Chunk& d, const Chunk& s) {
            const u32 base = static_cast<u32>(d.positions.size());
            d.positions.insert(d.positions.end(), s.positions.begin(), s.positions.end());
            d.normals.insert(d.normals.end(), s.normals.begin(), s.normals.end());
            d.uv0.insert(d.uv0.end(), s.uv0.begin(), s.uv0.end());
            for (u32 i : s.indices) d.indices.push_back(base + i);
        };
        move(dst.caps, src.caps);
        move(dst.walls, src.walls);
        move(dst.bevels, src.bevels);
        move(dst.backs, src.backs);
    };

    auto mesh = std::make_shared<TextMesh>();
    u32 emitted = 0;
    for (usize o = 0; o < n; ++o) {
        if (depth[o] & 1u) continue;
        // Teto do chanfro: cada contorno tem o seu (um traço fino não pode
        // encolher o chanfro da letra inteira), e o grupo usa o menor.
        f32 width = spec.bevelWidth;
        if (wantBevel) {
            width = std::min(width, kBevelLimit * contour_offset_limit(cs[o]));
            for (u32 h : holesOf[o]) width = std::min(width, kBevelLimit * contour_offset_limit(cs[h]));
        }
        // O recuo é recalculado a cada tentativa: quando o contorno comporta o
        // chanfro pedido, sai de primeira; quando não, ele encolhe até a tampa
        // triangular. Nunca sai malha quebrada — no pior caso sai sem chanfro.
        bool ok = false;
        for (u32 attempt = 0; attempt < 6 && !ok; ++attempt) {
            TextMesh local;
            ok = emit_group(local, in, o, zf, zb, d, width, segs, spec.bevelDepth, spec.bevelRoundness, uvMin, uvExtent);
            if (ok) merge(*mesh, local);
            width *= 0.5f;
        }
        if (!ok) {
            TextMesh local;
            if (!emit_group(local, in, o, zf, zb, d, 0.0f, 0, 0.0f, 0.0f, uvMin, uvExtent)) {
                detail = "contorno do texto nao triangulou"; return nullptr;
            }
            merge(*mesh, local);
        }
        ++emitted;
    }
    if (emitted == 0 || mesh->caps.indices.empty()) {
        detail = "contorno do texto nao triangulou";
        return nullptr;
    }
    compute_tangents(mesh->caps);
    compute_tangents(mesh->walls);
    compute_tangents(mesh->bevels);
    if (!mesh->backs.empty()) compute_tangents(mesh->backs);
    return mesh;
}

std::shared_ptr<const TextMesh> build_text_mesh(const text::Font& font, const Text3DSpec& spec, std::string& detail, i32 glyphIndex = -1) {
    TextData td;
    td.content = spec.content;
    td.size = 100.0f;                 // contorno medido a 100 px e levado a 1 = altura da fonte
    td.alignment = spec.alignment;
    std::vector<std::vector<Vec2>> raw;
    std::vector<u32> owners;
    if (!text::outline(font, td, raw, glyphIndex, &owners)) {
        detail = "texto sem letras visiveis";
        return nullptr;
    }
    // Variable/composite fonts can build one glyph from overlapping filled
    // contours (Roboto's A has separate stems and a crossbar). Font outlines
    // use nonzero winding; treating those parts as nested even/odd holes tears
    // the cap. Resolve each glyph separately with our shared vector clipper.
    // Work in glyph-relative pixels so grid rounding is independent of kerning
    // and the glyph's position in the text or separate-letter mode.
    std::vector<std::vector<Vec2>> clean;
    std::vector<u32> cleanOwners;
    for (usize first = 0; first < raw.size();) {
        usize end = first + 1;
        while (end < raw.size() && owners[end] == owners[first]) ++end;
        const Vec2 origin = raw[first][0];
        std::vector<vector::Contour> input, resolved;
        input.reserve(end - first);
        for (usize i = first; i < end; ++i) {
            vector::Contour contour;
            contour.pts.reserve(raw[i].size());
            for (Vec2 point : raw[i]) contour.pts.push_back(point - origin);
            input.push_back(std::move(contour));
        }
        vector::resolve_fill(input, vector::FillRule::NonZero, resolved);
        for (auto& contour : resolved) {
            for (Vec2& point : contour.pts) point = point + origin;
            clean.push_back(std::move(contour.pts)); cleanOwners.push_back(owners[first]);
        }
        first = end;
    }
    raw = std::move(clean); owners = std::move(cleanOwners);
    // Y para cima, 1 = altura da fonte.
    std::vector<std::vector<Vec2>> cs(raw.size());
    for (usize i = 0; i < raw.size(); ++i) {
        cs[i].reserve(raw[i].size());
        for (Vec2 p : raw[i]) cs[i].push_back(Vec2{p.x / 100.0f, -p.y / 100.0f});
    }
    if (spec.tubular) {
        auto mesh = std::make_shared<TextMesh>();
        auto& tube = mesh->walls;
        constexpr u32 kTubeSides = 8;
        constexpr u32 kRow = kTubeSides + 1;
        static const std::array<Vec2, kRow> section = [] {
            std::array<Vec2, kRow> circle{};
            for (u32 i = 0; i < kTubeSides; ++i) {
                const f32 angle = 2.f * kPi * static_cast<f32>(i) / static_cast<f32>(kTubeSides);
                circle[i] = {std::cos(angle), std::sin(angle)};
            }
            circle.back() = circle.front();
            return circle;
        }();
        // Sweep the resolved glyph contours, including counters, without cap
        // triangles. Weld the geometry visually at both UV seams.
        for (const auto& contour : cs) {
            const u32 count = static_cast<u32>(contour.size());
            if (count < 3) continue;
            f32 perimeter = 0.f;
            for (u32 i = 0; i < count; ++i) perimeter += (contour[(i + 1) % count] - contour[i]).length();
            if (perimeter <= 1e-5f) continue;
            const u32 base = static_cast<u32>(tube.positions.size());
            f32 along = 0.f;
            for (u32 step = 0; step <= count; ++step) {
                const u32 i = step % count;
                const Vec2 point = contour[i];
                const Vec2 incoming = (point - contour[(i + count - 1) % count]).normalized();
                const Vec2 outgoing = (contour[(i + 1) % count] - point).normalized();
                const Vec2 sum = incoming + outgoing;
                const Vec2 tangent = sum.length() > 1e-5f ? sum.normalized() : outgoing;
                const Vec2 outward{tangent.y, -tangent.x};
                const f32 miter = 1.f / std::max(.66f, tangent.dot(outgoing));
                for (u32 side = 0; side < kRow; ++side) {
                    const Vec2 arc = section[side];
                    const f32 radial = spec.tubeRadius * arc.x * miter;
                    tube.push({point.x + outward.x * radial, point.y + outward.y * radial, spec.tubeRadius * arc.y},
                        {outward.x * arc.x, outward.y * arc.x, arc.y},
                        {along / perimeter, static_cast<f32>(side) / static_cast<f32>(kTubeSides)});
                    tube.tangents.emplace_back(tangent.x, tangent.y, 0.f, 1.f);
                }
                if (step == count) break;
                for (u32 side = 0; side < kTubeSides; ++side) {
                    const u32 a = base + step * kRow + side;
                    tube.indices.insert(tube.indices.end(), {a, a + kRow, a + kRow + 1, a, a + kRow + 1, a + 1});
                }
                along += (contour[(i + 1) % count] - point).length();
            }
        }
        if (!tube.empty()) return mesh;
        detail = "contorno do texto sem percurso";
        return nullptr;
    }
    ContourMeshParams params;
    params.depth = spec.depth; params.bevel = spec.bevel; params.bevelSegments = spec.bevelSegments;
    params.bevelWidth = spec.bevelWidth; params.bevelDepth = spec.bevelDepth; params.bevelRoundness = spec.bevelRoundness;
    return mesh_from_contours(cs, owners, params, detail);
}


// --- cache da geometria ------------------------------------------------------
// A receita geométrica é pequena e o trabalho (contorno do glifo, triangulação
// com furos, chanfro, tangentes e a otimização de vértices) não é. Mexer só na
// cor ou na rugosidade reaproveita a malha já pronta — que é o caso comum,
// porque o painel reenvia a receita a cada arrasto.
struct GeomAsset {
    std::vector<Mesh> glyphMeshes;
    std::vector<u32> glyphUnits;   ///< 3 por letra visível: letra, palavra, linha
    std::vector<u32> logicalUnits;
    u32 chars = 0;
    u32 words = 0, lines = 0;
    std::vector<Primitive> primitives;
    Aabb bounds;        ///< caixa da malha (o `Engine` usa para enquadrar a layer)
    Aabb assetBounds;   ///< caixa da cena, já com o nó — é a que o asset expõe
    /// Estilo Brilho: uma célula por malha (letra, ou o texto todo) num mapa só, com a
    /// letra de leve desfocada e o halo. As cores entram no build_text3d.
    struct GlowCell { u32 x = 0, y = 0, w = 0, h = 0; Vec2 min{}, size{1, 1}; };
    std::vector<GlowCell> glowCells;
    std::vector<u8> glowFace, glowHalo;
    u32 glowWidth = 0, glowHeight = 0;
};

constexpr usize kGeomCacheMax = 8;
std::mutex& geom_cache_mutex() {
    static std::mutex m;
    return m;
}
std::unordered_map<std::string, std::shared_ptr<const GeomAsset>>& geom_cache() {
    static std::unordered_map<std::string, std::shared_ptr<const GeomAsset>> c;
    return c;
}

/// Chave do cache de geometria: FONTE (pelos bytes) + parâmetros + conteúdo.
///
/// A fonte entra pelo `content_id` e NÃO pelo endereço do objeto: o alocador
/// reaproveita o endereço de uma fonte já liberada (rotação do catálogo de
/// fontes, reabrir projeto com outra fonte padrão), e com o endereço na chave o
/// cache devolveria a malha da fonte ANTERIOR — o texto reaberto sairia com a
/// geometria de outra fonte, que é o "meu texto 3D virou outra coisa".
std::string geom_key(const text::Font& font, const Text3DSpec& s) {
    char buf[192];
    std::snprintf(buf, sizeof(buf), "%016llx|%u|%.5f|%u|%.5f|%.5f|%u|%.4f|%u|%zu",
                  static_cast<unsigned long long>(font.content_id()), s.alignment, static_cast<double>(s.depth),
                  s.bevel ? 1u : 0u, static_cast<double>(s.bevelWidth), static_cast<double>(s.bevelDepth),
                  s.bevelSegments, static_cast<double>(s.bevelRoundness), s.regionMaterials ? 1u : 0u,
                  s.content.size());
    // Cartoon: regiões separadas + a primitiva do contorno (só ele muda a chave;
    // a do estilo Padrão continua a mesma de antes).
    const char* glyphs = s.separateGlyphs ? "|glyphs|" : "|static|";
    std::string key = std::string(buf) + (s.style == kText3DStyleCartoon ? "|toon" : "") + glyphs;
    if (s.style == kText3DStyleGlow) {
        std::snprintf(buf, sizeof(buf), "glow|%.4f|%.4f|%.3f|", double(s.glowSize), double(s.dropLength), double(s.dropAngle));
        key += buf;
    }
    if (s.helix) {
        std::snprintf(buf, sizeof(buf), "helix|%.5f|%.5f|%.5f|%.5f|",
            double(s.helixRadius), double(s.helixTurns), double(s.helixPitch), double(s.helixPhase));
        key += buf;
    }
    if (s.tubular) {
        std::snprintf(buf, sizeof(buf), "tube|%.5f|", double(s.tubeRadius));
        key += buf;
    }
    return key + s.content;
}

void append_chunk(Primitive& p, const Chunk& c) {
    const u32 base = static_cast<u32>(p.positions.size());
    p.positions.insert(p.positions.end(), c.positions.begin(), c.positions.end());
    p.normals.insert(p.normals.end(), c.normals.begin(), c.normals.end());
    p.uv0.insert(p.uv0.end(), c.uv0.begin(), c.uv0.end());
    p.tangents.insert(p.tangents.end(), c.tangents.begin(), c.tangents.end());
    for (u32 i : c.indices) p.indices.push_back(base + i);
}

void place_helix_glyphs(GeomAsset& result, const Text3DSpec& spec, const std::vector<f32>& positions) {
    const auto [first, last] = std::minmax_element(positions.begin(), positions.end());
    const f32 span = *last - *first;
    const f32 rise = spec.helixPitch * spec.helixTurns;
    const f32 heading = spec.helixPhase * kDeg2Rad;
    const f32 tilt = std::atan2(spec.helixPitch, 2.f * kPi * spec.helixRadius);
    result.bounds = {};
    for (usize i = 0; i < result.glyphMeshes.size(); ++i) {
        Mesh& mesh = result.glyphMeshes[i];
        const f32 progress = span > 1e-5f ? (positions[i] - *first) / span - .5f : 0.f;
        const f32 angle = heading + progress * 2.f * kPi * spec.helixTurns;
        const Vec3 center = mesh.bounds.center();
        const Vec3 location{std::sin(angle) * spec.helixRadius, std::cos(angle) * spec.helixRadius, progress * rise};
        const Mat4 rotation = Mat4::from_quat(Quat::from_euler_zyx(0.f, -tilt, -angle));
        mesh.bounds = {};
        for (Primitive& primitive : mesh.primitives) {
            primitive.bounds = {};
            const bool outline = spec.style == kText3DStyleCartoon &&
                primitive.material == static_cast<i32>(kText3DOutlineMaterial);
            for (usize v = 0; v < primitive.positions.size(); ++v) {
                Vec3& p = primitive.positions[v];
                p = location + rotation.transform_point(p - center);
                primitive.bounds.add(p);
                if (v < primitive.normals.size()) {
                    Vec3& n = primitive.normals[v];
                    if (outline && v < primitive.uv1.size() && primitive.uv1[v].y > .5f)
                        n = location + rotation.transform_point(n - center);
                    else
                        n = rotation.transform_point(n);
                }
                if (v < primitive.tangents.size()) {
                    Vec4& tangent = primitive.tangents[v];
                    const Vec3 direction = rotation.transform_point(tangent.xyz());
                    tangent = {direction.x, direction.y, direction.z, tangent.w};
                }
            }
            mesh.bounds.add(primitive.bounds);
        }
        result.bounds.add(mesh.bounds);
    }
    // Keeping the glyphs individually animated is opt-in. Static helical
    // text uses one draw per used material, just like flat Text3D.
    if (!spec.separateGlyphs) {
        for (const Mesh& mesh : result.glyphMeshes) {
            for (const Primitive& source : mesh.primitives) {
                auto target = std::find_if(result.primitives.begin(), result.primitives.end(),
                    [&](const Primitive& candidate) { return candidate.material == source.material; });
                if (target == result.primitives.end()) {
                    result.primitives.push_back(source);
                    continue;
                }
                const u32 base = target->vertex_count();
                target->positions.insert(target->positions.end(), source.positions.begin(), source.positions.end());
                target->normals.insert(target->normals.end(), source.normals.begin(), source.normals.end());
                target->uv0.insert(target->uv0.end(), source.uv0.begin(), source.uv0.end());
                target->uv1.insert(target->uv1.end(), source.uv1.begin(), source.uv1.end());
                target->tangents.insert(target->tangents.end(), source.tangents.begin(), source.tangents.end());
                target->colors.insert(target->colors.end(), source.colors.begin(), source.colors.end());
                for (u32 index : source.indices) target->indices.push_back(base + index);
                target->bounds.add(source.bounds);
            }
        }
        result.glyphMeshes.clear();
    }
}

/// `fn(i)` para i em [0, count) em até 6 threads (esta inclusive). Cada índice
/// escreve só no resultado dele. Sem thread disponível, roda tudo aqui.
template <class Fn>
void parallel_glyphs(u32 count, const Fn& fn) {
    std::atomic<u32> next{0};
    const auto work = [&] {
        for (u32 i; (i = next.fetch_add(1, std::memory_order_relaxed)) < count;) fn(i);
    };
    const u32 hw = std::max(1u, std::thread::hardware_concurrency());
    const u32 threads = std::min({hw > 1 ? hw - 1 : 1u, 6u, count});
    std::vector<std::thread> pool;
#if defined(__cpp_exceptions)
    try {
        for (u32 i = 1; i < threads; ++i) pool.emplace_back(work);
    } catch (...) {
        // Processo no limite de threads: quem subiu continua; o resto roda aqui.
    }
#endif
    work();
    for (std::thread& t : pool) t.join();
}

// --- Brilho (2.0.0) -----------------------------------------------------------

/// Desfoque por três caixas (≈ gaussiana) numa célula, com sigma por eixo.
void blur_cell(std::vector<f32>& px, u32 w, u32 h, f32 sigmaX, f32 sigmaY) {
    std::vector<f32> tmp;
    const auto pass = [&](u32 count, u32 lines, u32 step, u32 lineStep, f32 sigma) {
        const int r = static_cast<int>(std::lround((std::sqrt(4.0f * sigma * sigma + 1.0f) - 1.0f) * 0.5f));
        if (r < 1) return;
        tmp.resize(count);
        const f32 norm = 1.0f / static_cast<f32>(2 * r + 1);
        for (u32 line = 0; line < lines; ++line) {
            f32* row = px.data() + static_cast<usize>(line) * lineStep;
            for (u32 k = 0; k < 3; ++k) {
                f32 sum = 0.0f;
                const int n = static_cast<int>(count);
                for (int i = 0; i < std::min(r, n); ++i) sum += row[static_cast<usize>(i) * step];
                for (int i = 0; i < n; ++i) {
                    if (i + r < n) sum += row[static_cast<usize>(i + r) * step];
                    if (i - r - 1 >= 0) sum -= row[static_cast<usize>(i - r - 1) * step];
                    tmp[static_cast<usize>(i)] = std::max(0.0f, sum * norm);
                }
                for (int i = 0; i < n; ++i) row[static_cast<usize>(i) * step] = tmp[static_cast<usize>(i)];
            }
        }
    };
    pass(w, h, 1, w, sigmaX);
    pass(h, w, w, 1, sigmaY);
}

/// Prepara a malha do Brilho: puxa o fundo na direção pedida, dá a cada malha a sua
/// célula no mapa (a letra e o halo) e põe o cartão do halo atrás dela. As caixas da
/// malha e da cena continuam as das LETRAS: o pivô e o enquadramento não mudam.
void decorate_glow(GeomAsset& geom, const Text3DSpec& spec) {
    std::vector<std::vector<Primitive>*> meshes;
    std::vector<Aabb> boxes;
    for (Mesh& m : geom.glyphMeshes) { meshes.push_back(&m.primitives); boxes.push_back(m.bounds); }
    if (meshes.empty()) { meshes.push_back(&geom.primitives); boxes.push_back(geom.bounds); }
    const u32 count = static_cast<u32>(meshes.size());
    const f32 halo = spec.glowSize, margin = std::max(0.08f, halo * 1.6f);
    const f32 angle = spec.dropAngle * kDeg2Rad;
    const Vec2 drop{std::cos(angle) * spec.dropLength, -std::sin(angle) * spec.dropLength};
    const u32 side = count == 1 ? 512u : count <= 16 ? 160u : count <= 64 ? 128u : 80u;
    const u32 columns = static_cast<u32>(std::ceil(std::sqrt(static_cast<f32>(count))));
    geom.glowCells.resize(count);
    for (u32 i = 0; i < count; ++i) {
        auto& cell = geom.glowCells[i];
        cell.min = Vec2{boxes[i].min.x - margin, boxes[i].min.y - margin};
        cell.size = Vec2{boxes[i].max.x - boxes[i].min.x + 2 * margin, boxes[i].max.y - boxes[i].min.y + 2 * margin};
        cell.w = cell.h = side;
        if (count == 1) {   // um cartão só: a célula acompanha a forma do texto
            const f32 ratio = cell.size.x / std::max(1e-4f, cell.size.y);
            if (ratio > 1.0f) cell.h = std::max(64u, static_cast<u32>(static_cast<f32>(side) / ratio));
            else cell.w = std::max(64u, static_cast<u32>(static_cast<f32>(side) * ratio));
        }
        cell.x = (i % columns) * side; cell.y = (i / columns) * side;
    }
    geom.glowWidth = count == 1 ? geom.glowCells[0].w : columns * side;
    geom.glowHeight = count == 1 ? geom.glowCells[0].h : ((count + columns - 1) / columns) * side;
    geom.glowFace.assign(static_cast<usize>(geom.glowWidth) * geom.glowHeight, 0);
    geom.glowHalo = geom.glowFace;

    const Aabb all = geom.bounds;
    const f32 textWidth = std::max(1e-4f, all.max.x - all.min.x);
    parallel_glyphs(count, [&](u32 i) {
        const auto& cell = geom.glowCells[i];
        const Vec2 scale{static_cast<f32>(cell.w) / cell.size.x, static_cast<f32>(cell.h) / cell.size.y};
        std::vector<f32> mask(static_cast<usize>(cell.w) * cell.h, 0.0f);
        // A letra vista de frente, com 4 amostras por ponto do mapa.
        for (const Primitive& p : *meshes[i])
            for (usize t = 0; t + 2 < p.indices.size(); t += 3) {
                Vec2 v[3];
                for (u32 k = 0; k < 3; ++k) {
                    const Vec3& q = p.positions[p.indices[t + k]];
                    v[k] = Vec2{(q.x - cell.min.x) * scale.x, (q.y - cell.min.y) * scale.y};
                }
                const f32 area = (v[1].x - v[0].x) * (v[2].y - v[0].y) - (v[1].y - v[0].y) * (v[2].x - v[0].x);
                if (area <= 1e-6f) continue;
                const int x0 = std::max(0, static_cast<int>(std::min({v[0].x, v[1].x, v[2].x}) - 1));
                const int x1 = std::min(static_cast<int>(cell.w) - 1, static_cast<int>(std::max({v[0].x, v[1].x, v[2].x}) + 1));
                const int y0 = std::max(0, static_cast<int>(std::min({v[0].y, v[1].y, v[2].y}) - 1));
                const int y1 = std::min(static_cast<int>(cell.h) - 1, static_cast<int>(std::max({v[0].y, v[1].y, v[2].y}) + 1));
                for (int y = y0; y <= y1; ++y)
                    for (int x = x0; x <= x1; ++x)
                        for (u32 s = 0; s < 4; ++s) {
                            const Vec2 q{static_cast<f32>(x) + ((s & 1u) ? .75f : .25f), static_cast<f32>(y) + ((s & 2u) ? .75f : .25f)};
                            bool inside = true;
                            for (u32 k = 0; k < 3 && inside; ++k) {
                                const Vec2 a = v[k], b = v[(k + 1) % 3];
                                inside = (b.x - a.x) * (q.y - a.y) - (b.y - a.y) * (q.x - a.x) >= 0.0f;
                            }
                            if (inside) mask[static_cast<usize>(y) * cell.w + static_cast<usize>(x)] += 0.25f;
                        }
            }
        for (f32& m : mask) m = std::min(1.0f, m);
        std::vector<f32> far = mask;
        blur_cell(mask, cell.w, cell.h, .05f * scale.x, .05f * scale.y);
        if (halo > 1e-3f) blur_cell(far, cell.w, cell.h, halo * .48f * scale.x, halo * .48f * scale.y);
        else std::fill(far.begin(), far.end(), 0.0f);
        for (u32 y = 0; y < cell.h; ++y)
            for (u32 x = 0; x < cell.w; ++x) {
                const usize from = static_cast<usize>(y) * cell.w + x;
                const usize to = static_cast<usize>(cell.y + y) * geom.glowWidth + cell.x + x;
                geom.glowFace[to] = static_cast<u8>(std::lround(mask[from] * 255.0f));
                geom.glowHalo[to] = static_cast<u8>(std::lround(std::sqrt(std::clamp(far[from], 0.0f, 1.0f)) * 255.0f));
            }

        f32 zMin = boxes[i].min.z, zMax = boxes[i].max.z;
        const f32 depth = std::max(1e-5f, zMax - zMin);
        const auto atlas = [&](f32 x, f32 y) {
            return Vec2{(static_cast<f32>(cell.x) + (x - cell.min.x) * scale.x) / static_cast<f32>(geom.glowWidth),
                        (static_cast<f32>(cell.y) + (y - cell.min.y) * scale.y) / static_cast<f32>(geom.glowHeight)};
        };
        for (Primitive& p : *meshes[i]) {
            p.uv1 = p.uv0;   // as UVs de sempre ficam para a imagem do usuário
            p.colors.assign(p.positions.size(), 0xFFFFFFFFu);
            p.bounds = {};
            for (usize v = 0; v < p.positions.size(); ++v) {
                Vec3& q = p.positions[v];
                const f32 back = std::clamp((zMax - q.z) / depth, 0.0f, 1.0f);
                if (p.material == 1) {
                    p.uv0[v] = Vec2{std::clamp((q.x - all.min.x) / textWidth, .004f, .996f), .004f + .992f * back};
                    // As faces da lateral se distinguem de leve, como no claro-escuro.
                    const Vec3& n = p.normals[v];
                    const u32 tone = static_cast<u32>(std::lround(std::clamp(.90f + .10f * (n.y * .8f - n.x * .6f), 0.0f, 1.0f) * 255.0f));
                    p.colors[v] = 0xFF000000u | tone << 16 | tone << 8 | tone;
                } else {
                    p.uv0[v] = atlas(q.x, q.y);
                }
                q.x += drop.x * back; q.y += drop.y * back;
                p.bounds.add(q);
            }
        }
        if (halo <= 1e-3f) return;
        Primitive card;
        const f32 z = zMin - .004f;
        for (u32 k = 0; k < 4; ++k) {
            const f32 x = cell.min.x + ((k & 1u) ? cell.size.x : 0.0f), y = cell.min.y + ((k & 2u) ? cell.size.y : 0.0f);
            const Vec2 half{.5f / static_cast<f32>(geom.glowWidth), .5f / static_cast<f32>(geom.glowHeight)};
            const Vec2 uv = atlas(x, y);
            card.positions.push_back(Vec3{x, y, z});
            card.normals.push_back(Vec3{0, 0, 1});
            card.tangents.push_back(Vec4{1, 0, 0, 1});
            card.uv0.push_back(Vec2{uv.x + ((k & 1u) ? -half.x : half.x), uv.y + ((k & 2u) ? -half.y : half.y)});
            card.uv1.push_back(card.uv0.back());
            card.colors.push_back(0xFFFFFFFFu);
            card.bounds.add(card.positions.back());
        }
        card.indices = {0, 1, 2, 2, 1, 3};
        card.material = static_cast<i32>(kText3DHaloMaterial);
        card.generatedTangents = true;
        meshes[i]->push_back(std::move(card));
    });
}

/// Os três mapas do Brilho (frente, lateral e halo), nas cores da receita.
void paint_glow(SceneAsset& asset, const GeomAsset& geom, const Text3DSpec& s) {
    const auto mix = [](Vec3 a, Vec3 b, f32 t) { return a + (b - a) * std::clamp(t, 0.0f, 1.0f); };
    const auto byte = [](f32 x) { return static_cast<u8>(std::lround(std::clamp(x, 0.0f, 1.0f) * 255.0f)); };
    const Vec3 front{s.color.x, s.color.y, s.color.z}, mid{s.glowColor.x, s.glowColor.y, s.glowColor.z};
    const Vec3 ends{s.glowEdgeColor.x, s.glowEdgeColor.y, s.glowEdgeColor.z};
    const Vec4 side4 = text3d_glow_side(s);
    const Vec3 side{side4.x, side4.y, side4.z};
    const Vec3 center = geom.bounds.center(), extent = geom.bounds.max - geom.bounds.min;
    // No meio o brilho é `glowColor`; palavra curta fica inteira nele.
    const f32 reach = std::max(extent.x * .24f, 1.25f);
    const auto middle = [&](f32 x) { const f32 d = (x - center.x - extent.x * .04f) / reach; return std::exp(-d * d); };
    Image face, wall, halo;
    face.name = "Glow face"; halo.name = "Glow halo"; wall.name = "Glow side";
    face.width = halo.width = geom.glowWidth; face.height = halo.height = geom.glowHeight;
    face.rgba.assign(geom.glowFace.size() * 4, 255); halo.rgba.assign(geom.glowHalo.size() * 4, 0);
    halo.hasAlpha = true;
    for (const auto& cell : geom.glowCells)
        for (u32 x = 0; x < cell.w; ++x) {
            const f32 m = middle(cell.min.x + (static_cast<f32>(x) + .5f) / static_cast<f32>(cell.w) * cell.size.x);
            const Vec3 tint = mix(ends, mid, m);
            // O tom claro do brilho, com que a frente se tinge.
            const Vec3 light = mix(tint, Vec3{1, 1, 1}, .18f);
            for (u32 y = 0; y < cell.h; ++y) {
                const usize i = static_cast<usize>(cell.y + y) * geom.glowWidth + cell.x + x;
                const f32 inner = std::clamp((1.0f - static_cast<f32>(geom.glowFace[i]) / 255.0f) * 2.0f, 0.0f, 1.0f);
                const f32 amount = s.glowStrength * (.28f * m + (.16f + .42f * m) * inner * inner);
                const Vec3 c = mix(front, light, amount);
                face.rgba[i * 4] = byte(c.x); face.rgba[i * 4 + 1] = byte(c.y); face.rgba[i * 4 + 2] = byte(c.z);
                // O mapa guarda a raiz: a cauda do halo fica sem faixas em 8 bits.
                const f32 root = static_cast<f32>(geom.glowHalo[i]) / 255.0f, h = root * root;
                // Perto da letra satura; longe some macio, sem degrau na borda do cartão.
                const f32 a = std::min(1.0f, s.glowStrength * 1.15f) * (1.0f - std::exp(-8.0f * std::max(0.0f, h - .0015f)));
                halo.rgba[i * 4] = byte(tint.x); halo.rgba[i * 4 + 1] = byte(tint.y); halo.rgba[i * 4 + 2] = byte(tint.z);
                halo.rgba[i * 4 + 3] = byte(a);
            }
        }
    wall.width = 128; wall.height = 256;
    wall.rgba.assign(static_cast<usize>(wall.width) * wall.height * 4, 255);
    const f32 length = std::hypot(extent.z, s.dropLength);
    for (u32 x = 0; x < wall.width; ++x) {
        const f32 along = (static_cast<f32>(x) + .5f) / static_cast<f32>(wall.width);
        const f32 m = middle(geom.bounds.min.x + along * extent.x);
        const Vec3 tint = mix(ends, mid, m) * (.50f + .38f * (1.0f - m));
        // O bloco comprido clareia de leve para o lado de lá, no tom azulado.
        const Vec3 away = side + Vec3{.055f, .085f, .125f} * (s.dropLength > .5f && s.toonSideAuto ? 1.0f : 0.0f);
        for (u32 y = 0; y < wall.height; ++y) {
            const f32 deep = (static_cast<f32>(y) + .5f) / static_cast<f32>(wall.height), d = deep * length;
            // Curta, a lateral é a cor do halo escurecida; no bloco ela só acende junto da letra.
            const f32 glow = std::min(1.0f, s.glowStrength * 1.25f) * std::exp(-d / (s.dropLength > .5f ? .22f : .9f));
            const Vec3 c = mix(mix(side, away, along * (.35f + .65f * deep)), tint, glow);
            const usize i = (static_cast<usize>(y) * wall.width + x) * 4;
            wall.rgba[i] = byte(c.x); wall.rgba[i + 1] = byte(c.y); wall.rgba[i + 2] = byte(c.z);
        }
    }
    const char* names[] = {"frente", "lateral", "chanfro", "halo"};
    for (u32 i = 0; i < 4; ++i) {
        Material m;
        m.name = names[i];
        m.metallic = 0.0f; m.roughness = 1.0f; m.specular = 0.0f;
        m.unlit = true;
        m.baseColorTex.image = i == 1 ? 1 : i == 3 ? 2 : 0;
        if (i == kText3DHaloMaterial) { m.alphaMode = AlphaMode::Blend; m.doubleSided = true; }
        asset.materials.push_back(std::move(m));
    }
    // A mesma cor, mais saturada: é com ela que a letra chega (animação Acender).
    const f32 low = std::min({mid.x, mid.y, mid.z}) * .35f, peak = std::max({mid.x, mid.y, mid.z, .01f}) - low;
    asset.textIgnite = Vec4{(mid.x - low) / peak * .93f, (mid.y - low) / peak * .93f, (mid.z - low) / peak * .93f, 1.0f};
    asset.stats.images = 3;
    asset.stats.imageBytes = face.rgba.size() + wall.rgba.size() + halo.rgba.size();
    asset.images.push_back(std::move(face)); asset.images.push_back(std::move(wall)); asset.images.push_back(std::move(halo));
}

/// Malha + otimização: o que o cache guarda. Devolve nulo com `detail` cheio.
std::shared_ptr<const GeomAsset> build_geom(const text::Font& font, const Text3DSpec& spec, std::string& detail, i32 glyphIndex = -1) {
    if ((spec.separateGlyphs || spec.helix) && glyphIndex < 0) {
        TextData text; text.content = spec.content; text.size = 100.f; text.alignment = spec.alignment;
        std::vector<text::ShapedGlyph> glyphs;
        text::shaped_glyphs(font, text, glyphs);
        if (glyphs.size() > 256) { detail = "Letter controls support up to 256 glyphs"; return nullptr; }
        auto result = std::make_shared<GeomAsset>();
        std::vector<u32> wordOf;
        u32 logicalWord = 0;
        bool inWord = false;
        for (usize byte = 0; byte < spec.content.size(); ++byte) {
            const u8 c = static_cast<u8>(spec.content[byte]);
            if ((c & 0xc0) == 0x80) continue;
            const bool space = c == ' ' || c == '\t' || c == '\n' || c == '\r' ||
                (c == 0xc2 && byte + 1 < spec.content.size() && static_cast<u8>(spec.content[byte + 1]) == 0xa0);
            if (!space && !inWord) inWord = true;
            if (space && inWord) { ++logicalWord; inWord = false; }
            wordOf.push_back(logicalWord);
        }
        result->chars = static_cast<u32>(wordOf.size());
        // Unidades dos animadores: a letra conta só as visíveis (a máquina de
        // escrever não para nos espaços); palavra nova depois de espaço ou de
        // troca de linha.
        bool gap = true;
        u32 word = 0, lastLine = 0;
        std::vector<f32> helixPositions;
        if (spec.helix) helixPositions.reserve(glyphs.size());
        f32 lineBase = 0.f, lineEnd = 0.f;
        // Cada letra é uma malha independente (contorno, triângulos, chanfro e
        // otimização): em paralelo. Um texto longo em fila prendia quem chama
        // por segundos no celular (ANR ao aplicar um preset, 2251).
        struct Built { std::shared_ptr<const GeomAsset> geometry; std::string error; };
        std::vector<Built> built(glyphs.size());
        parallel_glyphs(static_cast<u32>(glyphs.size()), [&](u32 i) {
#if defined(__cpp_exceptions)
            // Uma exceção que sai de uma thread encerra o app: vira erro da letra.
            try {
#endif
                built[i].geometry = build_geom(font, spec, built[i].error, static_cast<i32>(i));
#if defined(__cpp_exceptions)
            } catch (...) {
                built[i].geometry = nullptr;
                built[i].error = "sem memoria";
            }
#endif
        });
        for (u32 i = 0; i < glyphs.size(); ++i) {
            const std::string& glyphError = built[i].error;
            const auto& geometry = built[i].geometry;
            if (!geometry) {
                if (glyphError == "texto sem letras visiveis") { gap = true; continue; } // whitespace
                detail = glyphError;
                return nullptr; // Do not silently omit a letter that failed triangulation.
            }
            const u32 line = glyphs[i].line;
            if (!result->glyphMeshes.empty() && (gap || line != lastLine)) ++word;
            if (spec.helix) {
                if (line != lastLine) {
                    lineBase += lineEnd + .6f * static_cast<f32>(line - lastLine);
                    lineEnd = 0.f;
                }
                const f32 x = glyphs[i].x * .01f;
                const f32 width = geometry->bounds.extent().x;
                helixPositions.push_back(lineBase + x + width * .5f);
                lineEnd = std::max(lineEnd, x + width);
            }
            gap = false; lastLine = line;
            result->glyphUnits.insert(result->glyphUnits.end(), {static_cast<u32>(result->glyphMeshes.size()), word, line});
            const u32 cluster = glyphs[i].cluster;
            result->logicalUnits.insert(result->logicalUnits.end(), {cluster, cluster < wordOf.size() ? wordOf[cluster] : 0, line});
            result->words = word + 1;
            result->lines = std::max(result->lines, line + 1);
            Mesh mesh; mesh.name = "Letter " + std::to_string(result->glyphMeshes.size() + 1);
            mesh.bounds = geometry->bounds; mesh.primitives = geometry->primitives;
            result->bounds.add(mesh.bounds);
            result->glyphMeshes.push_back(std::move(mesh));
        }
        if (result->glyphMeshes.empty()) { detail = "text has no visible glyphs"; return nullptr; }
        if (spec.style == kText3DStyleGlow) decorate_glow(*result, spec);
        if (spec.helix) place_helix_glyphs(*result, spec, helixPositions);
        result->assetBounds = result->bounds;
        return result;
    }
    std::shared_ptr<const TextMesh> mesh = build_text_mesh(font, spec, detail, glyphIndex);
    if (!mesh) return nullptr;

    auto asset = std::make_unique<SceneAsset>();
    // Cartoon: a lateral tem cor própria (frente, lateral e chanfro separados).
    const bool toon = spec.style == kText3DStyleCartoon;
    const bool regions = spec.regionMaterials || toon || spec.style == kText3DStyleGlow;
    // Materiais de palha: só para o finalizador saber que nenhuma primitiva é
    // alpha-blend (as cores de verdade entram depois, no build_text3d).
    asset->materials.resize(regions ? 3u : 1u);
    auto chunk_primitive = [](const Chunk& c, i32 material) {
        Primitive p;
        append_chunk(p, c);
        p.material = material;
        p.generatedTangents = true;
        for (const Vec3& v : p.positions) p.bounds.add(v);
        return p;
    };
    Mesh mesh0;
    if (spec.tubular) {
        mesh0.primitives.push_back(chunk_primitive(mesh->walls, 0));
    } else if (regions) {
        if (!mesh->caps.empty()) mesh0.primitives.push_back(chunk_primitive(mesh->caps, 0));
        if (!mesh->walls.empty()) mesh0.primitives.push_back(chunk_primitive(mesh->walls, 1));
        if (!mesh->bevels.empty()) mesh0.primitives.push_back(chunk_primitive(mesh->bevels, 2));
    } else {
        Primitive p;
        append_chunk(p, mesh->caps);
        append_chunk(p, mesh->walls);
        append_chunk(p, mesh->bevels);
        p.material = 0;
        p.generatedTangents = true;
        for (const Vec3& v : p.positions) p.bounds.add(v);
        mesh0.primitives.push_back(std::move(p));
    }
    if (mesh0.primitives.empty()) {
        detail = "contorno do texto nao triangulou";
        return nullptr;
    }
    std::string name = spec.content.substr(0, spec.content.find('\n'));
    if (name.size() > 32) name.resize(32);
    if (name.empty()) name = "Texto 3D";
    mesh0.name = name;
    for (const Primitive& p : mesh0.primitives) {
        mesh0.bounds.add(p.bounds.min);
        mesh0.bounds.add(p.bounds.max);
    }
    asset->sourceName = name;
    asset->meshes.push_back(std::move(mesh0));
    scene3d::Node node;
    node.name = name;
    node.mesh = 0;
    asset->nodes.push_back(node);
    asset->roots.push_back(0);
    ImportOptions o;
    o.generateLods = false;   // o texto não pode perder serifa nem furo ao afastar
    ImportResult fin = finalize_scene_asset(std::move(asset), o);
    if (!fin.ok()) {
        detail = fin.detail.empty() ? std::string("nao foi possivel finalizar a malha") : fin.detail;
        return nullptr;
    }
    auto geom = std::make_shared<GeomAsset>();
    geom->primitives = std::move(fin.asset->meshes[0].primitives);
    geom->bounds = fin.asset->meshes[0].bounds;
    geom->assetBounds = fin.asset->bounds;
    // Contorno do Cartoon: depois do finalizador (ele não pode soldar nem
    // otimizar os vértices do casco/vincos — a "normal" dos vincos é a outra ponta).
    if (toon) {
        // A faixa de brilho do Cartoon (pbr.frag): no chanfro, uv1 = a direção
        // da normal no plano do texto (Y para cima, presa à letra — girar o
        // texto não muda onde fica o "em cima"). Frente e lateral: zero.
        for (Primitive& p : geom->primitives) {
            p.uv1.assign(p.positions.size(), Vec2{0.0f, 0.0f});
            if (p.material != 2) continue;
            for (usize v = 0; v < p.normals.size() && v < p.uv1.size(); ++v) {
                const Vec2 d{p.normals[v].x, p.normals[v].y};
                const f32 len = std::sqrt(d.x * d.x + d.y * d.y);
                if (len > 1e-4f) p.uv1[v] = Vec2{d.x / len, d.y / len};
            }
        }
        (void)append_toon_outline(geom->primitives, static_cast<i32>(kText3DOutlineMaterial));
    }
    if (spec.style == kText3DStyleGlow && glyphIndex < 0) decorate_glow(*geom, spec);

    return geom;
}

Material make_material(const char* name, const Text3DMaterial& m) {
    Material out;
    out.name = name;
    out.baseColor = Vec4{srgb_to_linear(m.color.x), srgb_to_linear(m.color.y), srgb_to_linear(m.color.z), 1.0f};
    out.metallic = std::clamp(m.metallic, 0.0f, 1.0f);
    out.roughness = std::clamp(m.roughness, 0.0f, 1.0f);
    // The panel exposes a scalar strength. PBR applies that separately from
    // the glTF specular tint, which stays neutral for generated materials.
    out.specular = std::clamp(m.specular, 0.0f, 1.0f);
    out.occlusionStrength = std::clamp(m.occlusion, 0.0f, 1.0f);
    out.emissive = Vec3{srgb_to_linear(m.emissive.x), srgb_to_linear(m.emissive.y), srgb_to_linear(m.emissive.z)};
    out.emissiveStrength = std::max(0.0f, m.emissiveStrength);
    return out;
}


// Original, deterministic wear maps: fine grain, irregular pits and scratches.
// Generate on material edits, not on frames; all letters/regions share 3 MiB.
void apply_weathered_metal(SceneAsset& asset) {
    // Roughness/color sliders reuse these maps rather than rerunning generation.
    static const std::vector<Image> maps = [] {
    constexpr int size = 512;
    constexpr usize pixels = size * size;
    auto index = [](int x, int y) { return (y & (size - 1)) * size + (x & (size - 1)); };
    auto hash = [](int x, int y) {
        u32 n = static_cast<u32>(x) * 1597334677u ^ static_cast<u32>(y) * 3812015801u ^ 0xA08EAu;
        n = (n ^ (n >> 16)) * 2246822519u;
        return static_cast<f32>((n ^ (n >> 13)) & 65535u) / 65535.f;
    };
    auto noise = [&](f32 x, f32 y, int period) {
        const int ix = static_cast<int>(std::floor(x)), iy = static_cast<int>(std::floor(y));
        f32 fx = x - ix, fy = y - iy; fx = fx * fx * (3 - 2 * fx); fy = fy * fy * (3 - 2 * fy);
        return lerpf(lerpf(hash(ix & (period - 1), iy & (period - 1)), hash((ix + 1) & (period - 1), iy & (period - 1)), fx),
                     lerpf(hash(ix & (period - 1), (iy + 1) & (period - 1)), hash((ix + 1) & (period - 1), (iy + 1) & (period - 1)), fx), fy);
    };
    std::vector<f32> heights(pixels), scratches(pixels, 0.f);
    for (int y = 0; y < size; ++y) for (int x = 0; x < size; ++x) {
        const f32 grain = hash(x, y), pores = std::max(0.f, .35f - noise(x / 8.f, y / 8.f, 64));
        heights[index(x, y)] = .035f * grain - .18f * pores;
    }
    // Short, intersecting machining marks. Periodic rasterization avoids seams.
    for (int line = 0; line < 700; ++line) {
        const f32 x = hash(line, 71) * size, y = hash(line, 72) * size;
        const f32 angle = line % 4 == 0 ? hash(line, 73) * kPi : -.45f + hash(line, 74) * .16f;
        const f32 length = 8 + hash(line, 75) * 105;
        const f32 strength = .25f + hash(line, 76) * .65f;
        for (f32 t = 0; t < length; t += .5f) {
            const int px = static_cast<int>(x + std::cos(angle) * t), py = static_cast<int>(y + std::sin(angle) * t);
            const f32 tapered = strength * std::min(1.f, std::min(t, length - t) * .25f);
            scratches[index(px, py)] = std::max(scratches[index(px, py)], tapered);
        }
    }
    for (usize i = 0; i < pixels; ++i) heights[i] -= scratches[i] * .07f;
    Image normal, mr, base;
    normal.name = "Metal microstructure"; mr.name = "Metal roughness and wear"; base.name = "Metal grain and scratches";
    for (Image* image : {&normal, &mr, &base}) { image->width = image->height = size; image->rgba.resize(pixels * 4); }
    auto byte = [](f32 x) { return static_cast<u8>(std::lround(std::clamp(x, 0.f, 1.f) * 255)); };
    for (int y = 0; y < size; ++y) for (int x = 0; x < size; ++x) {
        const usize i = index(x, y), k = i * 4;
        const f32 grain = hash(x, y), scratch = scratches[i];
        const f32 wear = noise(x / 64.f, y / 64.f, 8);
        const f32 pits = std::max(0.f, .24f - noise(x / 8.f, y / 8.f, 64)) * 2.f;
        const Vec3 n = Vec3{(heights[index(x - 1, y)] - heights[index(x + 1, y)]) * 2.4f,
                            (heights[index(x, y - 1)] - heights[index(x, y + 1)]) * 2.4f, 1.f}.normalized();
        normal.rgba[k] = byte(n.x * .5f + .5f); normal.rgba[k + 1] = byte(n.y * .5f + .5f);
        normal.rgba[k + 2] = byte(n.z * .5f + .5f); normal.rgba[k + 3] = 255;
        const f32 tone = .72f + .20f * grain + .12f * wear + .10f * scratch - pits;
        base.rgba[k] = base.rgba[k + 1] = base.rgba[k + 2] = byte(tone); base.rgba[k + 3] = 255;
        mr.rgba[k] = 255; mr.rgba[k + 1] = byte(.40f + .35f * wear + .20f * grain - .20f * scratch + pits);
        mr.rgba[k + 2] = byte(1.f - pits); mr.rgba[k + 3] = 255;
    }
    std::vector<Image> result{std::move(normal), std::move(mr), std::move(base)};
    for (auto& image : result) image.sharedRgba = std::make_shared<const std::vector<u8>>(std::move(image.rgba));
    return result;
    }();
    asset.images = maps;
    for (usize i = 0; i < asset.materials.size(); ++i) {
        auto& material = asset.materials[i];
        material.normalTex.image = 0; material.normalScale = i == 2 ? .25f : 1.f;
        material.metallicRoughnessTex.image = 1;
        material.baseColorTex.image = 2;
        const Vec2 repeats{i == 0 ? 2.f : 4.f, 1.f};
        material.normalTex.scale = material.metallicRoughnessTex.scale = material.baseColorTex.scale = repeats;
    }
    asset.stats.images = 3; asset.stats.imageBytes = 512 * 512 * 12;
}

// Small, tileable PBR maps generated once per material recipe. Color and
// geometry stay independent; changing finish never retriangulates a glyph.
void apply_surface_finish(SceneAsset& asset, u32 finish) {
    if (finish == 0) return;
    if (finish == 4) { apply_weathered_metal(asset); return; }
    constexpr u32 size = 128;
    auto hash = [](int x, int y) {
        u32 n = (static_cast<u32>(x) & 127u) * 1597334677u ^ (static_cast<u32>(y) & 127u) * 3812015801u;
        n = (n ^ (n >> 16)) * 2246822519u;
        return static_cast<f32>((n ^ (n >> 13)) & 65535u) / 65535.f;
    };
    auto height = [&](int x, int y) {
        const f32 u = static_cast<f32>(x) / size, v = static_cast<f32>(y) / size;
        if (finish == 1) return .12f * hash(0, y) + .01f * hash(x, y); // directional machining
        if (finish == 2) {
            const f32 line = std::abs(std::sin((u * 13.f + v * 29.f) * kPi));
            return .10f * std::pow(std::max(0.f, 1.f - line * 12.f), 2.f) + .035f * hash(x, y);
        }
        return .10f * std::sin(u * 16.f * kPi) * std::sin(v * 16.f * kPi) + .02f * hash(x, y);
    };
    Image normal; normal.name = "Surface normal"; normal.width = normal.height = size;
    Image mr; mr.name = "Surface roughness"; mr.width = mr.height = size;
    normal.rgba.resize(size * size * 4); mr.rgba.resize(size * size * 4);
    auto byte = [](f32 x) { return static_cast<u8>(std::lround(std::clamp(x, 0.f, 1.f) * 255.f)); };
    for (u32 y = 0; y < size; ++y) for (u32 x = 0; x < size; ++x) {
        const int ix = static_cast<int>(x), iy = static_cast<int>(y);
        const Vec3 n = Vec3{-(height(ix + 1, iy) - height(ix - 1, iy)) * 2.f,
                            -(height(ix, iy + 1) - height(ix, iy - 1)) * 2.f, 1.f}.normalized();
        const usize k = (static_cast<usize>(y) * size + x) * 4;
        normal.rgba[k] = byte(n.x * .5f + .5f); normal.rgba[k + 1] = byte(n.y * .5f + .5f);
        normal.rgba[k + 2] = byte(n.z * .5f + .5f); normal.rgba[k + 3] = 255;
        mr.rgba[k] = 255; mr.rgba[k + 1] = byte(.5f + .5f * hash(finish == 1 ? 0 : ix, iy));
        mr.rgba[k + 2] = mr.rgba[k + 3] = 255;
    }
    asset.images.push_back(std::move(normal)); asset.images.push_back(std::move(mr));
    for (auto& material : asset.materials) {
        material.normalTex.image = 0; material.normalTex.scale = {4, 4};
        material.metallicRoughnessTex.image = 1; material.metallicRoughnessTex.scale = {4, 4};
    }
    asset.stats.images = 2; asset.stats.imageBytes = size * size * 8;
}

} // namespace

std::string text3d_geometry_key(const text::Font& font, const Text3DSpec& spec) { return geom_key(font, spec); }

bool append_toon_outline(std::vector<Primitive>& primitives, i32 material, f32 creaseDegrees) {
    // --- 1. Soldar por posição: frente, lateral e chanfro repetem o vértice
    // do vinco com normais diferentes; aqui eles viram um só.
    struct QKey {
        i64 x, y, z;
        bool operator==(const QKey&) const noexcept = default;
    };
    struct QHash {
        usize operator()(const QKey& k) const noexcept {
            u64 h = static_cast<u64>(k.x) * 0x9E3779B97F4A7C15ull;
            h ^= static_cast<u64>(k.y) + 0x7F4A7C159E3779B9ull + (h << 6) + (h >> 2);
            h ^= static_cast<u64>(k.z) + 0x94D049BB133111EBull + (h << 6) + (h >> 2);
            return static_cast<usize>(h);
        }
    };
    std::unordered_map<QKey, u32, QHash> weld;
    std::vector<Vec3> pos;
    std::vector<u32> tri;   // 3 índices soldados por triângulo
    for (const Primitive& p : primitives) {
        if (p.material == material) continue;   // nunca o contorno de um contorno
        std::vector<u32> map(p.positions.size());
        for (usize v = 0; v < p.positions.size(); ++v) {
            const Vec3 q = p.positions[v];
            if (!std::isfinite(q.x) || !std::isfinite(q.y) || !std::isfinite(q.z)) return false;
            const QKey k{std::llround(static_cast<f64>(q.x) * 1e5), std::llround(static_cast<f64>(q.y) * 1e5),
                         std::llround(static_cast<f64>(q.z) * 1e5)};
            const auto [it, added] = weld.try_emplace(k, static_cast<u32>(pos.size()));
            if (added) pos.push_back(q);
            map[v] = it->second;
        }
        for (usize i = 0; i + 2 < p.indices.size(); i += 3) {
            if (p.indices[i] >= map.size() || p.indices[i + 1] >= map.size() || p.indices[i + 2] >= map.size()) continue;
            const u32 a = map[p.indices[i]], b = map[p.indices[i + 1]], c = map[p.indices[i + 2]];
            if (a == b || b == c || a == c) continue;
            tri.insert(tri.end(), {a, b, c});
        }
    }
    const usize faces = tri.size() / 3;
    if (faces == 0 || pos.size() > 0x3FFFFFFFu) return false;

    // --- 2. Normal de cada face e a normal suave (por ângulo) de cada vértice.
    std::vector<Vec3> faceN(faces);
    std::vector<Vec3> smooth(pos.size(), Vec3{0, 0, 0});
    std::vector<u8> faceOk(faces, 0);
    for (usize f = 0; f < faces; ++f) {
        const u32* t = &tri[f * 3];
        const Vec3 n = (pos[t[1]] - pos[t[0]]).cross(pos[t[2]] - pos[t[0]]);
        const f32 len = n.length();
        if (!(len > 1e-12f)) continue;
        faceN[f] = n * (1.0f / len);
        faceOk[f] = 1;
        for (u32 k = 0; k < 3; ++k) {
            const Vec3 e0 = pos[t[(k + 1) % 3]] - pos[t[k]], e1 = pos[t[(k + 2) % 3]] - pos[t[k]];
            const f32 l0 = e0.length(), l1 = e1.length();
            if (!(l0 > 1e-12f && l1 > 1e-12f)) continue;
            const f32 angle = std::acos(std::clamp(e0.dot(e1) / (l0 * l1), -1.0f, 1.0f));
            smooth[t[k]] += faceN[f] * angle;
        }
    }

    // --- 3. Arestas: as que dobram mais que `creaseDegrees` viram vinco.
    struct EdgeFaces { u32 first = 0; u32 count = 0; bool crease = false; };
    std::unordered_map<u64, EdgeFaces> edges;
    edges.reserve(faces * 2);
    const f32 creaseCos = std::cos(std::clamp(creaseDegrees, 1.0f, 179.0f) * kPi / 180.0f);
    for (usize f = 0; f < faces; ++f) {
        if (!faceOk[f]) continue;
        const u32* t = &tri[f * 3];
        for (u32 k = 0; k < 3; ++k) {
            const u32 a = std::min(t[k], t[(k + 1) % 3]), b = std::max(t[k], t[(k + 1) % 3]);
            EdgeFaces& e = edges[(static_cast<u64>(a) << 32) | b];
            if (e.count == 0) e.first = static_cast<u32>(f);
            else if (faceN[e.first].dot(faceN[f]) < creaseCos) e.crease = true;
            ++e.count;
        }
    }

    // --- 4. A primitiva: casco (ordem invertida) + quadrilátero de cada vinco.
    Primitive out;
    out.material = material;
    out.generatedNormals = false;
    out.generatedTangents = true;
    // Só vinco de verdade (duas faces dobrando). Aresta de UMA face só aparece
    // onde a triangulação tem junção em T (o lado comprido de um triângulo
    // encosta em dois menores): ela é plana e o traço cruzaria a frente da letra.
    // A silhueta aberta (se houver) fica com o casco.
    const usize creases = static_cast<usize>(std::count_if(edges.begin(), edges.end(), [](const auto& kv) {
        return kv.second.crease && kv.second.count >= 2;
    }));
    out.positions.reserve(pos.size() + creases * 4);
    out.normals.reserve(pos.size() + creases * 4);
    out.uv1.reserve(pos.size() + creases * 4);
    out.indices.reserve(faces * 3 + creases * 12);
    for (usize v = 0; v < pos.size(); ++v) {
        const f32 len = smooth[v].length();
        out.positions.push_back(pos[v]);
        out.normals.push_back(len > 1e-12f ? smooth[v] * (1.0f / len) : Vec3{0, 0, 1});
        out.uv1.push_back(Vec2{0.0f, 0.0f});
    }
    for (usize f = 0; f < faces; ++f) {
        if (!faceOk[f]) continue;
        const u32* t = &tri[f * 3];
        out.indices.insert(out.indices.end(), {t[0], t[2], t[1]});
    }
    // Vinco A→B: (ponta, outra ponta, lado). Em B o lado vai com o sinal
    // trocado (a direção para a outra ponta inverte): os quatro cantos ficam
    // A+, A−, B+, B−. As duas ordens entram (o quadrilátero nunca é recortado
    // pela face de trás, qualquer que seja o lado da câmera).
    for (const auto& [key, e] : edges) {
        if (!(e.crease && e.count >= 2)) continue;
        const u32 a = static_cast<u32>(key >> 32), b = static_cast<u32>(key & 0xFFFFFFFFu);
        const u32 base = static_cast<u32>(out.positions.size());
        const Vec3 A = pos[a], B = pos[b];
        out.positions.insert(out.positions.end(), {A, A, B, B});
        out.normals.insert(out.normals.end(), {B, B, A, A});
        out.uv1.insert(out.uv1.end(), {Vec2{1, 1}, Vec2{-1, 1}, Vec2{-1, 1}, Vec2{1, 1}});
        // base+0 = A+, base+1 = A−, base+2 = B+ (lado −1 em B), base+3 = B−.
        out.indices.insert(out.indices.end(), {base, base + 1, base + 2, base + 1, base + 3, base + 2,
                                               base, base + 2, base + 1, base + 1, base + 2, base + 3});
    }
    out.uv0.assign(out.positions.size(), Vec2{0, 0});
    out.tangents.assign(out.positions.size(), Vec4{1, 0, 0, 1});
    for (const Vec3& p : pos) out.bounds.add(p);
    if (out.positions.size() > 0xFFFFFFFFull) return false;
    primitives.push_back(std::move(out));
    return true;
}

bool apply_text3d_material_preset(Text3DSpec& s, u32 preset) noexcept {
    if (preset >= kText3DMaterialPresetCount) return false;
    s.specular = 1; s.emissive = {}; s.emissiveStrength = 1;
    s.surfaceFinish = preset == 2 ? 1u : 0u;
    s.regionMaterials = false;
    // Os materiais PBR desligam o Cartoon; o Cartoon (14) liga.
    s.style = preset == kText3DPresetCartoon || preset == kText3DPresetInkPoster ? kText3DStyleCartoon
            : preset == kText3DPresetGlow || preset == kText3DPresetGlowBlock ? kText3DStyleGlow : kText3DStyleStandard;
    switch (preset) {
        case 0: s.bevel = true; s.color = {.95f, .96f, .98f, 1}; s.metallic = 1; s.roughness = .05f; break;
        case 1: s.bevel = true; s.color = {1, .77f, .34f, 1}; s.metallic = 1; s.roughness = .18f; break;
        case 2: s.color = {.78f, .79f, .8f, 1}; s.metallic = 1; s.roughness = .45f; break;
        case 3: s.color = {.9f, .1f, .12f, 1}; s.metallic = 0; s.roughness = .08f; break;
        case 4: s.color = {.85f, .85f, .86f, 1}; s.metallic = 0; s.roughness = .92f; s.specular = .15f; break;
        case 5: s.color = {.1f, 1, .85f, 1}; s.metallic = 0; s.roughness = .35f; s.emissive = {.1f, 1, .85f}; s.emissiveStrength = 3.5f; break;
        case 6:
            s.depth = .22f; s.bevel = true; s.bevelWidth = .012f; s.bevelDepth = .018f;
            s.bevelSegments = 3; s.bevelRoundness = .45f;
            s.surfaceFinish = 4; s.regionMaterials = true;
            s.color = {.66f, .68f, .72f, 1}; s.metallic = .98f; s.roughness = .43f;
            s.side = Text3DMaterial{}; s.side.color = {.32f, .13f, .065f, 1}; s.side.metallic = .8f; s.side.roughness = .4f;
            s.bevelMat = Text3DMaterial{}; s.bevelMat.color = {1.f, .70f, .24f, 1}; s.bevelMat.metallic = .88f; s.bevelMat.roughness = .23f;
            s.bevelMat.emissive = {1.f, .27f, .015f}; s.bevelMat.emissiveStrength = .08f;
            break;
        // 0.4.0: estilos de tipografia 3D comuns em motion (cada um mexe também
        // na geometria; conteúdo, fonte e animação continuam os do usuário).
        case 7: // Inflado ("puffy"): filete largo e redondo, plástico brilhante.
            s.depth = .3f; s.bevel = true; s.bevelWidth = .06f; s.bevelDepth = .12f;
            s.bevelSegments = 8; s.bevelRoundness = 1;
            s.color = {1, .45f, .72f, 1}; s.metallic = 0; s.roughness = .12f;
            break;
        case 8: // Retrô anos 80: frente cromada, lateral magenta, chanfro ciano.
            s.depth = .35f; s.bevel = true; s.bevelWidth = .02f; s.bevelDepth = .03f;
            s.bevelSegments = 2; s.bevelRoundness = 0; s.regionMaterials = true;
            s.color = {.92f, .94f, 1, 1}; s.metallic = 1; s.roughness = .06f;
            s.side = Text3DMaterial{}; s.side.color = {.75f, .1f, .62f, 1}; s.side.metallic = .3f; s.side.roughness = .3f;
            s.bevelMat = Text3DMaterial{}; s.bevelMat.color = {.2f, .95f, 1, 1}; s.bevelMat.metallic = .2f; s.bevelMat.roughness = .2f;
            s.bevelMat.emissive = {.2f, .95f, 1}; s.bevelMat.emissiveStrength = 1.5f;
            break;
        case 9: // Borda neon: frente escura, só o chanfro acende.
            s.depth = .12f; s.bevel = true; s.bevelWidth = .025f; s.bevelDepth = .02f;
            s.bevelSegments = 4; s.bevelRoundness = 1; s.regionMaterials = true;
            s.color = {.04f, .04f, .06f, 1}; s.metallic = 0; s.roughness = .25f;
            s.side = Text3DMaterial{}; s.side.color = {.06f, .06f, .08f, 1}; s.side.roughness = .5f;
            s.bevelMat = Text3DMaterial{}; s.bevelMat.color = {1, .2f, .85f, 1};
            s.bevelMat.emissive = {1, .2f, .85f}; s.bevelMat.emissiveStrength = 4;
            break;
        case 10: // Bloco (extrusão longa, "sombra longa"): lateral no mesmo tom, mais escura.
            s.depth = 1.0f; s.bevel = false; s.regionMaterials = true;
            s.color = {1, .82f, .2f, 1}; s.metallic = 0; s.roughness = .5f;
            s.side = Text3DMaterial{}; s.side.color = {.62f, .35f, .05f, 1}; s.side.roughness = .6f;
            s.bevelMat = s.side;
            break;
        case 11: // Gelo: claro, quase espelhado, reflexo forte.
            s.bevel = true; s.bevelWidth = .015f; s.bevelDepth = .02f; s.bevelSegments = 3; s.bevelRoundness = .6f;
            s.color = {.78f, .92f, 1, 1}; s.metallic = .1f; s.roughness = .03f; s.specular = 1;
            s.emissive = {.05f, .12f, .2f}; s.emissiveStrength = .6f;
            break;
        case 12: // Pedra esculpida: profunda, chanfro reto, áspera e sem brilho.
            s.depth = .45f; s.bevel = true; s.bevelWidth = .03f; s.bevelDepth = .03f;
            s.bevelSegments = 1; s.bevelRoundness = 0; s.surfaceFinish = 3;
            s.color = {.55f, .53f, .5f, 1}; s.metallic = 0; s.roughness = .95f; s.specular = .1f;
            break;
        case 13: // Ouro rosé.
            s.bevel = true; s.bevelWidth = .018f; s.bevelDepth = .02f; s.bevelSegments = 4; s.bevelRoundness = 1;
            s.color = {.98f, .68f, .6f, 1}; s.metallic = 1; s.roughness = .16f;
            break;
        case 14: // Cartoon (0.5.4): cel chapado, lateral mais escura, brilho em
            // cima e contorno grosso. O chanfro é uma faixa quase plana (recua a
            // frente sem afundar): é nele que a faixa clara aparece, e o vinco
            // entre ele e a lateral ganha o traço escuro.
            s.depth = .26f; s.bevel = true; s.bevelWidth = .035f; s.bevelDepth = .004f;
            s.bevelSegments = 1; s.bevelRoundness = 0;
            s.color = {.96f, .45f, .55f, 1}; s.metallic = 0; s.roughness = 1; s.specular = 0;
            s.toonSideAuto = true; s.toonHighlight = .6f;
            s.outlineColor = {.106f, .098f, .176f, 1}; s.outlineWidth = 10;
            break;
        case kText3DPresetInkPoster:
            s.depth = .53f;
            s.bevel = false;
            s.color = {1, 1, 1, 1};
            s.metallic = 0; s.roughness = 1; s.specular = 0;
            s.toonSideAuto = false;
            s.toonSideColor = {.018f, .018f, .023f, 1};
            s.toonHighlight = 0;
            s.outlineColor = {.94f, .94f, .96f, 1};
            s.outlineWidth = 2.5f;
            break;
        case kText3DPresetGlow:        // Brilho: frente acesa, lateral curta e halo difuso.
        case kText3DPresetGlowBlock:   // O mesmo, com a lateral comprida na diagonal.
            s.depth = preset == kText3DPresetGlow ? .16f : .3f;
            s.bevel = false;
            s.color = {1, 1, 1, 1};
            s.metallic = 0; s.roughness = 1; s.specular = 0;
            s.toonSideAuto = true;
            s.glowColor = {.24f, .44f, .95f, 1}; s.glowEdgeColor = {.40f, .78f, .88f, 1};
            s.glowSize = .75f; s.glowStrength = .75f;
            s.dropLength = preset == kText3DPresetGlow ? 0.0f : 9.0f; s.dropAngle = 45.0f;
            break;
    }
    return true;
}

ImportResult build_text3d(const text::Font& font, const Text3DSpec& spec,
    const std::function<std::string(const std::string&)>& resolvePath, u32 maxTextureSize, u64 memoryBudget) {
    ImportResult res;
    const std::string key = geom_key(font, spec);
    std::shared_ptr<const GeomAsset> geom;
    {
        std::lock_guard<std::mutex> lock(geom_cache_mutex());
        const auto it = geom_cache().find(key);
        if (it != geom_cache().end()) geom = it->second;
    }
    if (!geom) {
        geom = build_geom(font, spec, res.detail);
        if (!geom) {
            res.error = ImportError::NoGeometry;
            if (res.detail.empty()) res.detail = "texto sem geometria";
            return res;
        }
        std::lock_guard<std::mutex> lock(geom_cache_mutex());
        auto& cache = geom_cache();
        if (cache.size() >= kGeomCacheMax) cache.clear();
        cache[key] = geom;
    }

    auto asset = std::make_unique<SceneAsset>();
    std::string name = spec.content.substr(0, spec.content.find('\n'));
    if (name.size() > 32) name.resize(32);
    asset->sourceName = name.empty() ? "Texto 3D" : name;
    const bool toon = spec.style == kText3DStyleCartoon;
    if (toon) {
        // Cartoon: cel chapado. A frente e o chanfro na cor da frente (a faixa
        // de brilho sai do chanfro de cima, no shader), a lateral no tom escuro,
        // e o contorno — material 3 — com a largura da receita.
        Text3DMaterial front = spec.front_material();
        Text3DMaterial side = front;
        side.color = text3d_cartoon_side(spec);
        const f32 highlight = std::clamp(spec.toonHighlight, 0.0f, 1.0f);
        Material m0 = make_material("frente", front), m1 = make_material("lateral", side), m2 = make_material("chanfro", front);
        for (Material* m : {&m0, &m1, &m2}) {
            m->toon = 1;
            m->metallic = 0.0f; m->roughness = 1.0f; m->specular = 0.0f; m->specularColor = Vec3{0, 0, 0};
        }
        m0.toonParam = highlight; m2.toonParam = highlight;
        Text3DMaterial ink;
        ink.color = spec.outlineColor;
        Material m3 = make_material("contorno", ink);
        m3.toon = 2;
        m3.toonParam = std::clamp(spec.outlineWidth, 0.0f, kText3DOutlineMaxWidth);
        m3.metallic = 0.0f; m3.roughness = 1.0f; m3.specular = 0.0f;
        asset->materials.push_back(std::move(m0));
        asset->materials.push_back(std::move(m1));
        asset->materials.push_back(std::move(m2));
        asset->materials.push_back(std::move(m3));
    } else if (spec.style == kText3DStyleGlow) {
        paint_glow(*asset, *geom, spec);
    } else if (spec.regionMaterials) {
        asset->materials.push_back(make_material("frente", spec.front_material()));
        asset->materials.push_back(make_material("lateral", spec.side));
        asset->materials.push_back(make_material("chanfro", spec.bevelMat));
    } else {
        asset->materials.push_back(make_material("texto", spec.front_material()));
    }
    // O acabamento é relevo PBR: o Cartoon é chapado e não o usa.
    if (spec.style == kText3DStyleStandard) apply_surface_finish(*asset, std::min(spec.surfaceFinish, 4u));
    if (!spec.texturePath.empty()) {
        Image image;
        const std::string path = resolvePath ? resolvePath(spec.texturePath) : spec.texturePath;
        const u64 held = scene_asset_memory_bytes(*asset);
        if (held < memoryBudget && load_shape3d_texture(path, maxTextureSize, image, memoryBudget - held)) {
            image.name = "Text texture";
            const i32 index = static_cast<i32>(asset->images.size());
            asset->images.push_back(std::move(image));
            for (auto& material : asset->materials) {
                if (material.toon == 2) continue;   // o contorno do Cartoon é tinta lisa
                // No Brilho a imagem veste só a frente (nas UVs de sempre, guardadas em uv1).
                if (spec.style == kText3DStyleGlow) {
                    if (material.name != "frente") continue;
                    material.baseColorTex.texCoord = 1;
                }
                material.baseColorTex.image = index;
                material.baseColorTex.scale = {1, 1};
                material.authoredBaseColorTexture = true;
            }
        } else {
            // Missing companion media must not make the whole text invisible.
            asset->missingTextures.push_back(spec.texturePath);
        }
    }
    asset->bounds = geom->assetBounds;
    if (spec.separateGlyphs) {
        asset->textGlyphLayout = true;
        asset->meshes = geom->glyphMeshes;
        asset->textUnits = geom->glyphUnits;
        asset->textWords = geom->words;
        asset->textLines = geom->lines;
        asset->textLogicalUnits = geom->logicalUnits;
        asset->textChars = geom->chars;
        for (u32 i = 0; i < asset->meshes.size(); ++i) {
            scene3d::Node node; node.name = asset->meshes[i].name; node.mesh = static_cast<i32>(i);
            asset->nodes.push_back(node); asset->roots.push_back(static_cast<i32>(i));
        }
    } else {
        Mesh mesh0;
        mesh0.name = asset->sourceName;
        mesh0.bounds = geom->bounds;
        mesh0.primitives = geom->primitives;
        asset->meshes.push_back(std::move(mesh0));
        scene3d::Node node; node.name = asset->sourceName; node.mesh = 0;
        asset->nodes.push_back(node); asset->roots.push_back(0);
    }



    res.error = ImportError::None;
    res.asset = std::move(asset);
    return res;
}


namespace {

u32 text3d_hash(u32 a, u32 b, u32 c, u32 d) noexcept {
    u32 h = a * 747796405u + b * 2891336453u + c * 1181783497u + d * 3266489917u;
    h = ((h >> ((h >> 28u) + 4u)) ^ h) * 277803737u;
    return (h >> 22u) ^ h;
}

/// −1..1, liso no tempo (interpolação suave entre valores sorteados a cada 1 unidade).
f32 text3d_smooth_noise(u32 letter, u32 channel, u32 seed, f64 t) noexcept {
    const f64 k = std::floor(t);
    const f32 f = static_cast<f32>(t - k);
    const u32 ki = static_cast<u32>(static_cast<i64>(k));
    const auto at = [&](u32 step) { return static_cast<f32>(text3d_hash(letter, channel, seed, step) & 65535u) / 32767.5f - 1.f; };
    const f32 s = f * f * (3.f - 2.f * f);
    return at(ki) + (at(ki + 1u) - at(ki)) * s;
}

/// Layout por NÓ, o mesmo para as letras do texto 3D e as partes das formas
/// 3D (cada nó com malha = uma unidade, na ordem dos nós). `radial` (formas):
/// o espaçamento vira "Espalhar", afastando cada parte do centro nos três
/// eixos; no texto ele só abre as letras em X, como sempre.
void apply_node_layout(const SceneAsset& asset, const Layer& layer, f64 localTime, std::vector<Mat4>& nodeWorld,
                       EffectTypeId type, bool radial) {
    if (!asset.bounds.valid()) return;
    const f32 span = std::max(.01f, asset.bounds.extent().x);
    const f32 origin = asset.bounds.center().x;
    const Vec3 origin3 = asset.bounds.center();
    for (const auto& effect : layer.effects) {
        if (!effect.enabled || effect.type != type) continue;
        static constexpr f32 defaults[] = {0, 0, 0, 0, 100, 0, 1, 256, 100, 0, 0, 1, 0, 1};
        static constexpr f32 minima[] = {-36000, -36000, -36000, -360, 10, -720, 1, 1, 0, 0, 0, 0, 0, 0};
        static constexpr f32 maxima[] = {36000, 36000, 36000, 360, 500, 720, 256, 256, 100, 30, 100, 9999, 100, 10};
        constexpr u32 kParams = 14;
        f32 v[kParams];
        auto evaluate = [&](u32 i, f64 time) {
            const f64 floorTime = std::floor(time);
            f32 value = i < effect.params.size() ? effect.params[i].constant.as_float() : defaults[i];
            if (const Track* track = layer.tracks.find(TrackProperty::EffectParam, effect.id, param_track_key(i, 0))) {
                const f32 a = track->value_or(FrameIndex{static_cast<i64>(floorTime)}, value);
                const f32 b = track->value_or(FrameIndex{static_cast<i64>(floorTime) + 1}, value);
                value = lerpf(a, b, static_cast<f32>(time - floorTime));
            }
            return std::isfinite(value) ? std::clamp(value, minima[i], maxima[i]) : defaults[i];
        };
        for (u32 i = 0; i < kParams; ++i) v[i] = evaluate(i, localTime);
        const f32 amount = v[8] * .01f;
        // Aleatório: até ±180° por eixo e ±0,6 altura de letra, por letra.
        const f32 randomAmount = v[12] * .01f;
        const f32 letterHeight = std::max(.01f, asset.bounds.extent().y);
        const f32 bend = v[3] * kDeg2Rad * amount;
        const f32 spacing = lerpf(1.f, v[4] * .01f, amount);
        for (u32 i = 0; i < asset.nodes.size() && i < nodeWorld.size(); ++i) {
            if (i + 1 < static_cast<u32>(std::lround(v[6])) || i + 1 > static_cast<u32>(std::lround(v[7]))) continue;
            const i32 mesh = asset.nodes[i].mesh;
            if (mesh < 0 || static_cast<usize>(mesh) >= asset.meshes.size()) continue;
            const Vec3 center = asset.meshes[mesh].bounds.center();
            const f32 x = (center.x - origin) * spacing;
            const f32 phase = x / span;
            Vec3 target{origin + x, center.y, center.z};
            if (radial) {
                target.y = origin3.y + (center.y - origin3.y) * spacing;
                target.z = origin3.z + (center.z - origin3.z) * spacing;
            }
            if (std::abs(bend) > 1e-5f) {
                const f32 radius = span / bend;
                target.x = origin + std::sin(phase * bend) * radius;
                target.z += (std::cos(phase * bend) - 1.f) * radius;
            }
            // Only authored rotation keys are delayed: no automatic animation.
            const f64 letterTime = localTime - (i + 1 - static_cast<u32>(std::lround(v[6]))) * v[9];
            u32 hash = (i + 1) * 747796405u + static_cast<u32>(v[11]) * 2891336453u;
            hash = ((hash >> ((hash >> 28u) + 4u)) ^ hash) * 277803737u;
            hash = (hash >> 22u) ^ hash;
            const f32 variation = 1.f + (static_cast<f32>(hash & 65535u) / 32767.5f - 1.f) * v[10] * .01f;
            f32 rnd[6] = {0, 0, 0, 0, 0, 0};
            if (randomAmount > 1e-5f) {
                // Ruído liso por letra e canal: cada letra segue o SEU caminho,
                // todas se mexendo juntas; o mesmo instante dá o mesmo valor
                // (preview = export). Velocidade 0 = espalhadas e paradas.
                const f64 phaseT = localTime / 30.0 * static_cast<f64>(v[13]);
                for (u32 c = 0; c < 6; ++c) rnd[c] = text3d_smooth_noise(i + 1, c, static_cast<u32>(v[11]), phaseT);
            }
            const Mat4 orient = Mat4::from_quat(Quat::from_euler_zyx(
                (evaluate(0, letterTime) * variation + v[5] * phase + rnd[0] * 180.f * randomAmount) * kDeg2Rad * amount,
                (evaluate(1, letterTime) * variation + rnd[1] * 180.f * randomAmount) * kDeg2Rad * amount + phase * bend,
                (evaluate(2, letterTime) * variation + rnd[2] * 180.f * randomAmount) * kDeg2Rad * amount));
            target += Vec3{rnd[3], rnd[4], rnd[5]} * (0.6f * letterHeight * randomAmount);
            nodeWorld[i] = Mat4::translation(target) * orient * Mat4::translation(-center) * nodeWorld[i];
        }
    }
}

} // namespace

void apply_text3d_layout(const SceneAsset& asset, const Layer& layer, f64 localTime, std::vector<Mat4>& nodeWorld) {
    if (!asset.textGlyphLayout) return;
    apply_node_layout(asset, layer, localTime, nodeWorld, effect_type_id(effect_keys::kText3DLayout), false);
}

// Formas 3D (declarada em Shape3D.hpp): a mesma conta das letras, parte a parte.
void apply_shape3d_layout(const SceneAsset& asset, const Layer& layer, f64 localTime, std::vector<Mat4>& nodeWorld) {
    if (!asset.shapeParts) return;
    apply_node_layout(asset, layer, localTime, nodeWorld, effect_type_id(effect_keys::kShape3DLayout), true);
}

// =============================================================================
// Animação de texto 3D: animadores de camada por letra/palavra/linha
// =============================================================================

namespace {

/// O que os animadores por letra não fazem sozinhos: no Acender, a cor do halo na
/// letra que chega (assenta primeiro, clareia depois); no Flutuar, a palavra inteira
/// girando devagar em volta do próprio centro.
void apply_living_text(const SceneAsset& asset, const Layer& layer, f64 localTime, f64 fps, const std::vector<text::GlyphUnits>& units,
                       usize n, std::vector<Mat4>& nodeWorld, std::vector<f32>& nodeOpacity, std::vector<Vec4>* nodeFill) {
    for (u32 ai = 0; ai < layer.layerAnimators.size(); ++ai) {
        const LayerAnimator& a = layer.layerAnimators[ai];
        if (!a.enabled) continue;
        const i32 preset = text3d_anim_preset_of(a);
        const f32 strength = std::clamp(layeranim::param_at(layer.tracks, ai, layeranim::kStrength, localTime, a.strength) * .01f, 0.0f, 1.0f);
        if (preset == kText3DAnimIgnite && nodeFill && nodeFill->size() >= n) {
            const Track* tr = layer.tracks.find(TrackProperty::LayerAnimParam, ai, layeranim::kProgress);
            if (!tr || tr->keys.empty()) continue;
            const Vec4 hot = asset.textIgnite.w > 0.0f ? asset.textIgnite : Vec4{.17f, .40f, .95f, 1.0f};
            const f64 delay = static_cast<f64>(layeranim::param_at(layer.tracks, ai, layeranim::kDelay, localTime, a.delayMs)) * .001 * fps;
            const u32 count = a.unit == 2 ? std::max(1u, asset.textWords) : a.unit == 3 ? std::max(1u, asset.textLines) : static_cast<u32>(n);
            // Na entrada a cor anda mais devagar que o movimento; na saída acende junto.
            const f64 origin = static_cast<f64>(tr->keys.front().time.value), slow = a.exit || a.loop ? 1.0 : 2.6;
            for (usize i = 0; i < n; ++i) {
                u32 unit = a.unit == 2 ? units[i].wordIndex : a.unit == 3 ? units[i].lineIndex : units[i].charIndex;
                unit = std::min(unit, count - 1);
                const f64 t = localTime - static_cast<f64>(a.exit ? count - 1 - unit : unit) * delay;
                const f64 at = a.exit ? t : origin + (t - origin) / slow;
                const f32 p = std::clamp(layeranim::param_at(layer.tracks, ai, layeranim::kProgress, at, a.progress) * .01f, 0.0f, 1.0f);
                const f32 w = (1.0f - p * p * (3.0f - 2.0f * p)) * strength;
                if (!(w > 0.0f)) continue;
                // A letra fica inteira logo no começo: meio transparente, a lateral apareceria por dentro.
                if (i < nodeOpacity.size()) nodeOpacity[i] = std::min(1.0f, nodeOpacity[i] * 3.0f);
                Vec4& f = (*nodeFill)[i];
                const Vec4 from = f.w > 0.0f ? f : Vec4{1, 1, 1, 0};
                f = Vec4{lerpf(from.x, srgb_to_linear(hot.x), w), lerpf(from.y, srgb_to_linear(hot.y), w),
                         lerpf(from.z, srgb_to_linear(hot.z), w), std::max(from.w, 1.0f)};
                if (from.w <= 0.0f) f = Vec4{srgb_to_linear(hot.x), srgb_to_linear(hot.y), srgb_to_linear(hot.z), w};
            }
        } else if (preset == kText3DAnimDrift && asset.bounds.valid()) {
            const f64 speed = static_cast<f64>(layeranim::param_at(layer.tracks, ai, layeranim::kWiggleSpeed, localTime, a.wiggleSpeed));
            const f64 cycles = localTime / fps * speed * .5;
            const f32 swing = -layeranim::wave_value(0, cycles + .18) * strength, late = -layeranim::wave_value(0, cycles + .05) * strength;
            const Vec3 pivot = asset.bounds.center();
            const f32 size = 1.0f - .05f * swing;
            const Mat4 body = Mat4::translation(pivot)
                * Mat4::from_quat(Quat::from_euler_zyx(5.0f * late * kDeg2Rad, 15.0f * swing * kDeg2Rad, -6.0f * late * kDeg2Rad))
                * Mat4::scale(Vec3{size, size, size}) * Mat4::translation(-pivot);
            for (usize i = 0; i < n; ++i) nodeWorld[i] = body * nodeWorld[i];
        }
    }
}

} // namespace

void apply_text3d_animators(const SceneAsset& asset, const Layer& layer, f64 localTime, f64 fps, std::vector<Mat4>& nodeWorld,
                            std::vector<f32>& nodeOpacity, std::vector<Vec4>* nodeFill) {
    nodeOpacity.clear();
    if (nodeFill) nodeFill->clear();
    // Formas 3D também: cada parte é uma unidade (textUnits = parte, parte, 0).
    const bool transform = asset.textGlyphLayout && text::has_rig_animators(layer.text);
    const bool presets = asset.textGlyphLayout && text::has_animators(layer.text);
    if ((!asset.textGlyphLayout && !asset.shapeParts) ||
        (!layeranim::has_units(layer) && !transform && !presets)) return;
    const usize n = std::min(asset.nodes.size(), nodeWorld.size());
    if (n == 0 || asset.textUnits.size() < n * 3) return;
    std::vector<text::GlyphUnits> units(n);
    for (usize i = 0; i < n; ++i) units[i] = text::GlyphUnits{asset.textUnits[i * 3], asset.textUnits[i * 3 + 1], asset.textUnits[i * 3 + 2]};
    std::vector<text::GlyphUnits> logical = units;
    if (asset.textLogicalUnits.size() >= n * 3)
        for (usize i = 0; i < n; ++i) logical[i] = {asset.textLogicalUnits[i * 3], asset.textLogicalUnits[i * 3 + 1], asset.textLogicalUnits[i * 3 + 2]};
    const u32 chars = asset.textChars ? asset.textChars : static_cast<u32>(n);
    std::vector<text::GlyphAnim> anim(n);
    if (presets) text::evaluate_text_animators(layer.text, layer.tracks, localTime, fps, logical,
        chars, std::max(1u, asset.textWords), std::max(1u, asset.textLines), anim, false);
    // A MESMA avaliação das letras do texto 2D (progresso, atraso, curva, saída, wiggle).
    layeranim::apply_to_glyphs(layer, localTime, fps > 0.0 ? fps : 30.0, units, static_cast<u32>(n), std::max(1u, asset.textWords),
                               std::max(1u, asset.textLines), 0.5f, anim);
    constexpr f32 kPx = 0.01f;   // 100 px do animador = 1 altura de letra
    std::vector<Mat4> transforms;
    if (transform) {
        text::TextLayout layout;
        layout.chars = chars; layout.words = std::max(1u, asset.textWords); layout.lines = std::max(1u, asset.textLines);
        layout.quads.resize(n);
        for (usize i = 0; i < n; ++i) {
            const i32 mesh = asset.nodes[i].mesh;
            if (mesh < 0 || static_cast<usize>(mesh) >= asset.meshes.size()) continue;
            const auto& bounds = asset.meshes[static_cast<usize>(mesh)].bounds;
            auto& q = layout.quads[i];
            q.x0 = bounds.min.x / kPx; q.x1 = bounds.max.x / kPx;
            q.y0 = -bounds.max.y / kPx; q.y1 = -bounds.min.y / kPx;
            q.charIndex = logical[i].charIndex; q.wordIndex = logical[i].wordIndex; q.lineIndex = logical[i].lineIndex;
        }
        const f32 unitScale = std::max(1e-6f, layer.model.unitScale);
        Vec3 anchor = layer.transform.anchor;
        for (u32 axis = 0; axis < 3; ++axis) {
            const auto* tr = layer.tracks.find(static_cast<TrackProperty>(static_cast<u16>(TrackProperty::AnchorX) + axis));
            if (!tr) continue;
            f32& value = axis == 0 ? anchor.x : axis == 1 ? anchor.y : anchor.z;
            value = tr->value_or(FrameIndex{static_cast<i64>(std::floor(localTime))}, value);
        }
        const Vec3 pivot{(layer.model.pivot.x + anchor.x / unitScale) / kPx,
                         (-layer.model.pivot.y + anchor.y / unitScale) / kPx,
                         (layer.model.pivot.z - anchor.z / unitScale) / kPx};
        text::evaluate_text_rigs(layer, localTime, layout, anim, transforms, &pivot);
    }
    nodeOpacity.assign(n, 1.0f);
    if (nodeFill) nodeFill->resize(n);
    // Presets can group the pivot by word/line, exactly like normal text.
    // Compute these before mutating any node so seeking is order-independent.
    std::vector<Aabb> wordBounds(std::max(1u, asset.textWords)), lineBounds(std::max(1u, asset.textLines));
    for (usize i = 0; i < n; ++i) {
        const i32 mesh = asset.nodes[i].mesh;
        if (mesh < 0 || static_cast<usize>(mesh) >= asset.meshes.size()) continue;
        const Aabb& b = asset.meshes[static_cast<usize>(mesh)].bounds;
        for (u32 corner = 0; corner < 8; ++corner) {
            const Vec3 p = nodeWorld[i].transform_point({corner & 1 ? b.max.x : b.min.x,
                corner & 2 ? b.max.y : b.min.y, corner & 4 ? b.max.z : b.min.z});
            if (logical[i].wordIndex < wordBounds.size()) wordBounds[logical[i].wordIndex].add(p);
            if (logical[i].lineIndex < lineBounds.size()) lineBounds[logical[i].lineIndex].add(p);
        }
    }
    for (usize i = 0; i < n; ++i) {
        const text::GlyphAnim& g = anim[i];
        const i32 mesh = asset.nodes[i].mesh;
        if (mesh < 0 || static_cast<usize>(mesh) >= asset.meshes.size()) continue;
        // Pivô = centro da letra onde o layout a pôs.
        const Aabb* group = g.anchorGrouping == 1 && logical[i].wordIndex < wordBounds.size() ? &wordBounds[logical[i].wordIndex]
            : g.anchorGrouping == 2 && logical[i].lineIndex < lineBounds.size() ? &lineBounds[logical[i].lineIndex] : nullptr;
        const Vec3 pivot = group && group->valid() ? group->center()
            : nodeWorld[i].transform_point(asset.meshes[static_cast<usize>(mesh)].bounds.center());
        const Vec3 move{(g.translate.x + g.trackingShift) * kPx, -g.translate.y * kPx, g.translate.z * kPx};
        // Y do 2D aponta para baixo: X e Z giram ao contrário na cena (Y para cima).
        const Mat4 orient = Mat4::from_quat(Quat::from_euler_zyx(-g.rotation.x * kDeg2Rad, g.rotation.y * kDeg2Rad, -g.rotation.z * kDeg2Rad));
        const Mat4 size = Mat4::scale(Vec3{g.scale.x, g.scale.y, (g.scale.x + g.scale.y) * 0.5f});
        const Mat4 flipY = Mat4::scale({1, -1, 1});
        nodeWorld[i] = Mat4::translation(pivot + move) * orient * flipY * g.skewTransform * flipY * size * Mat4::translation(-pivot) * nodeWorld[i];
        if (transform) nodeWorld[i] = Mat4::scale({kPx, -kPx, kPx}) * transforms[i]
            * Mat4::scale({1 / kPx, -1 / kPx, 1 / kPx}) * nodeWorld[i];
        nodeOpacity[i] = std::isfinite(g.opacity) ? std::clamp(g.opacity * g.fillOpacity, 0.0f, 1.0f) : 1.0f;
        if (nodeFill) (*nodeFill)[i] = {srgb_to_linear(g.fill.x), srgb_to_linear(g.fill.y), srgb_to_linear(g.fill.z), g.fill.w};
    }
    apply_living_text(asset, layer, localTime, fps > 0.0 ? fps : 30.0, units, n, nodeWorld, nodeOpacity, nodeFill);
}

namespace {

constexpr const char* kText3DAnimTag = "text3d:";

/// O estado "de onde vem" de cada preset (px e graus no sentido do 2D).
struct AnimRecipe {
    f32 opacity = 0.0f, posX = 0.0f, posY = 0.0f, scale = 100.0f, rotX = 0.0f, rotY = 0.0f, rotZ = 0.0f;
    u8 ease = 1;
};

AnimRecipe recipe_of(u32 preset) noexcept {
    AnimRecipe r;
    switch (preset) {
        case 0: break;                                                                   // fade
        case 1: r.posY = 60.0f; break;                                                   // subir
        case 2: r.posY = -90.0f; r.ease = 3; break;                                      // cair
        case 3: r.scale = 0.0f; r.ease = 3; break;                                       // pop
        case 4: r.rotY = 360.0f; break;                                                  // giro Y
        case 5: r.rotX = 90.0f; r.ease = 3; break;                                       // virar X
        case 6: r.ease = 0; break;                                                       // máquina de escrever
        case 7: r.opacity = 100.0f; r.posY = 35.0f; r.ease = 2; break;                   // onda
        case 8: r.posY = 70.0f; r.rotX = -100.0f; r.rotY = 25.0f; r.scale = 60.0f; r.ease = 3; break;   // cascata 3D
        case 9: r.scale = 300.0f; break;                                                 // zoom
        case 10: r.rotZ = -70.0f; r.ease = 3; break;                                     // balanço
        case kText3DAnimIgnite: r.posX = 26.0f; r.posY = 85.0f; r.scale = 72.0f; r.rotX = -48.0f; r.rotY = 28.0f; r.rotZ = 16.0f; break;
        case kText3DAnimDrift: r.opacity = 100.0f; break;                                // só o balanço contínuo
        default: break;
    }
    return r;
}

} // namespace

i32 text3d_anim_preset_of(const LayerAnimator& a, u32* mode) noexcept {
    const std::string tag = kText3DAnimTag;
    if (a.name.rfind(tag, 0) != 0) return -1;
    unsigned p = 0, m = 0;
    if (std::sscanf(a.name.c_str() + tag.size(), "%u:%u", &p, &m) != 2 || p >= kText3DAnimPresetCount || m >= kText3DAnimModeCount) return -1;
    if (mode) *mode = m;
    return static_cast<i32>(p);
}

bool apply_text3d_anim_preset(Layer& layer, i32 preset, u32 mode, u32 unit, u32 unitCount, f32 durationSec, f32 staggerMs,
                              f64 fps) {
    if (mode >= kText3DAnimModeCount || preset >= static_cast<i32>(kText3DAnimPresetCount)) return false;
    if (fps <= 0.0 || !std::isfinite(fps)) fps = 30.0;
    // Sai o preset anterior deste modo (com as trilhas; as dos seguintes descem um índice).
    for (u32 i = 0; i < layer.layerAnimators.size();) {
        u32 m = 0;
        if (text3d_anim_preset_of(layer.layerAnimators[i], &m) < 0 || m != mode) { ++i; continue; }
        layer.layerAnimators.erase(layer.layerAnimators.begin() + i);
        layer.tracks.remove_if([&](const Track& t) { return t.property == TrackProperty::LayerAnimParam && t.effectIndex == i; });
        for (u32 k = 0; k < layer.tracks.size(); ++k) {
            Track& t = layer.tracks.at(k);
            if (t.property == TrackProperty::LayerAnimParam && t.effectIndex > i && t.effectIndex != kInvalidIndex) --t.effectIndex;
        }
    }
    if (preset < 0) return true;
    if (layer.layerAnimators.size() >= 32) return false;
    const AnimRecipe r = recipe_of(static_cast<u32>(preset));
    LayerAnimator a;
    a.name = std::string(kText3DAnimTag) + std::to_string(preset) + ":" + std::to_string(mode);
    a.unit = static_cast<u8>(std::clamp<u32>(unit, 1, 3));
    a.exit = mode == kText3DAnimOut;
    a.loop = mode == kText3DAnimLoop;
    a.ease = r.ease;
    a.delayMs = layeranim::clamp_param(layeranim::kDelay, std::isfinite(staggerMs) ? staggerMs : 60.0f);
    a.fromOpacity = r.opacity;
    a.fromPosX = r.posX;
    a.fromPosY = r.posY;
    a.fromScale = a.fromScaleY = r.scale;
    a.fromRotX = r.rotX; a.fromRotY = r.rotY; a.fromRotation = r.rotZ;
    if (preset == kText3DAnimDrift) {
        const f32 pace = std::isfinite(durationSec) ? std::clamp(durationSec, 0.1f, 30.0f) : 0.6f;
        a.wigglePosX = 1.6f; a.wigglePosY = 3.2f; a.wiggleScale = 3.5f; a.wiggleRotation = 4.5f;
        a.wiggleSpeed = layeranim::clamp_param(layeranim::kWiggleSpeed, .36f / pace);
        a.wiggleSeed = 27;
    }
    const u32 index = static_cast<u32>(layer.layerAnimators.size());
    layer.tracks.remove_if([&](const Track& t) { return t.property == TrackProperty::LayerAnimParam && t.effectIndex >= index; });
    layer.layerAnimators.push_back(a);
    // Progresso 0 -> 100 % em `durationSec` (a máquina de escrever: 1 quadro).
    const i64 first = layer.local_time(layer.start).value;
    const i64 last = layer.local_time(FrameIndex{std::max(layer.start.value, layer.end.value - 1)}).value;
    const i64 span = std::max<i64>(1, last - first);
    const f64 dur = std::isfinite(durationSec) ? std::clamp(static_cast<f64>(durationSec), 0.05, 30.0) : 0.6;
    const i64 frames = preset == 6 ? 1 : std::clamp<i64>(static_cast<i64>(std::lround(dur * fps)), 1, span);
    Track& tr = layer.tracks.get_or_create(TrackProperty::LayerAnimParam, index, layeranim::kProgress);
    tr.clear();
    if (a.exit) {
        // A saída inverte a ordem: a última unidade a sair é a primeira do
        // texto e ela precisa terminar no fim da camada.
        const f64 stagger = static_cast<f64>(a.delayMs) * 0.001 * fps * static_cast<f64>(std::max(1u, unitCount) - 1);
        const i64 end = std::max(first + frames, last - static_cast<i64>(std::lround(stagger)));
        (void)tr.set(FrameIndex{end - frames}, 100.0f, Interpolation::Linear);
        (void)tr.set(FrameIndex{end}, 0.0f, Interpolation::Linear);
    } else {
        (void)tr.set(FrameIndex{first}, 0.0f, Interpolation::Linear);
        (void)tr.set(FrameIndex{first + frames}, 100.0f, Interpolation::Linear);
    }
    return true;
}

// ===== Imagem 3D =============================================================
Image3DSpec::Image3DSpec() {
    front.color = Vec4{1.0f, 1.0f, 1.0f, 1.0f}; front.roughness = 0.45f; front.specular = 0.5f;
    side.color = Vec4{0.62f, 0.64f, 0.68f, 1.0f}; side.metallic = 0.85f; side.roughness = 0.34f;
    bevelMat.color = Vec4{0.86f, 0.87f, 0.9f, 1.0f}; bevelMat.metallic = 1.0f; bevelMat.roughness = 0.2f;
    back = side;
}

void sanitize_image3d(Image3DSpec& s) noexcept {
    const auto clamp = [](f32 v, f32 lo, f32 hi, f32 def) { return std::isfinite(v) ? std::clamp(v, lo, hi) : def; };
    s.depth = clamp(s.depth, 0.0f, 10.0f, 0.14f);
    s.threshold = clamp(s.threshold, 0.05f, 0.95f, 0.5f);
    s.bevelWidth = clamp(s.bevelWidth, 0.0f, 0.5f, 0.012f);
    s.bevelDepth = clamp(s.bevelDepth, 0.0f, 0.5f, 0.012f);
    s.bevelRoundness = clamp(s.bevelRoundness, 0.0f, 1.0f, 1.0f);
    s.bevelSegments = std::clamp(s.bevelSegments, 1u, 8u);
}

std::string encode_image3d(const Image3DSpec& s) {
    char head[120];
    std::snprintf(head, sizeof(head), "v1;d=%.4f;th=%.3f;bv=%u%.4f/%.4f/%.3f/%u;", static_cast<double>(s.depth), static_cast<double>(s.threshold),
                  s.bevel ? 1u : 0u, static_cast<double>(s.bevelWidth), static_cast<double>(s.bevelDepth), static_cast<double>(s.bevelRoundness), s.bevelSegments);
    std::string out = std::string(kImage3DScheme) + head;
    write_material(out, "m0", s.front); write_material(out, "m1", s.side);
    write_material(out, "m2", s.bevelMat); write_material(out, "m3", s.back);
    out += "img=";
    constexpr char hex[] = "0123456789abcdef";
    for (unsigned char c : s.imagePath) { out += hex[c >> 4]; out += hex[c & 15]; }
    return out + ";";
}

bool decode_image3d(const std::string& src, Image3DSpec& out) {
    const std::string scheme = kImage3DScheme;
    if (src.rfind(scheme, 0) != 0) return false;
    const std::string head = src.substr(scheme.size());
    Image3DSpec s;
    read_material(head, "m0", s.front); read_material(head, "m1", s.side);
    read_material(head, "m2", s.bevelMat); read_material(head, "m3", s.back);
    bool hasImage = false;
    usize i = 0;
    while (i < head.size()) {
        usize j = head.find(';', i);
        if (j == std::string::npos) j = head.size();
        const std::string kv = head.substr(i, j - i);
        if (kv.rfind("d=", 0) == 0) s.depth = std::strtof(kv.c_str() + 2, nullptr);
        else if (kv.rfind("th=", 0) == 0) s.threshold = std::strtof(kv.c_str() + 3, nullptr);
        else if (kv.rfind("bv=", 0) == 0 && kv.size() > 4) {
            s.bevel = kv[3] == '1';
            float w = s.bevelWidth, d = s.bevelDepth, r = s.bevelRoundness; unsigned n = s.bevelSegments;
            if (std::sscanf(kv.c_str() + 4, "%f/%f/%f/%u", &w, &d, &r, &n) == 4) { s.bevelWidth = w; s.bevelDepth = d; s.bevelRoundness = r; s.bevelSegments = n; }
        } else if (kv.rfind("img=", 0) == 0) {
            const auto digit = [](char c) -> int { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1; };
            std::string path;
            for (usize k = 4; k + 1 < kv.size(); k += 2) {
                const int a = digit(kv[k]), b = digit(kv[k + 1]);
                if (a < 0 || b < 0 || (a == 0 && b == 0)) return false;
                path += static_cast<char>((a << 4) | b);
            }
            s.imagePath = std::move(path);
            hasImage = !s.imagePath.empty();
        }
        i = j + 1;
    }
    if (!hasImage) return false;
    sanitize_image3d(s);
    out = std::move(s);
    return true;
}

namespace {

/// Espalha a cor para dentro das áreas transparentes e fecha o alfa: sem isso
/// a borda da textura e os mips puxam o preto do fundo do PNG para a silhueta.
std::shared_ptr<const std::vector<u8>> bleed_pixels(const std::vector<u8>& source, u32 w, u32 h) {
    auto out = std::make_shared<std::vector<u8>>(source);
    std::vector<u8>& px = *out;
    const usize count = static_cast<usize>(w) * h;
    std::vector<u8> state(count);   // 0 sem cor, 1 com cor, 2 na fila
    for (usize i = 0; i < count; ++i) state[i] = px[i * 4 + 3] >= 16 ? 1 : 0;
    const auto around = [&](u32 i, auto&& visit) {
        const u32 x = i % w, y = i / w;
        if (x > 0) visit(i - 1);
        if (x + 1 < w) visit(i + 1);
        if (y > 0) visit(i - w);
        if (y + 1 < h) visit(i + w);
    };
    std::vector<u32> frontier, next;
    const auto enqueue = [&](u32 k) { if (state[k] == 0) { state[k] = 2; next.push_back(k); } };
    for (u32 i = 0; i < count; ++i) if (state[i] == 1) around(i, enqueue);
    for (int pass = 0; pass < 24 && !next.empty(); ++pass) {
        frontier.swap(next);
        next.clear();
        for (const u32 i : frontier) {
            u32 r = 0, g = 0, b = 0, n = 0;
            around(i, [&](u32 k) { if (state[k] == 1) { r += px[k * 4]; g += px[k * 4 + 1]; b += px[k * 4 + 2]; ++n; } });
            if (n == 0) continue;
            px[i * 4] = static_cast<u8>(r / n); px[i * 4 + 1] = static_cast<u8>(g / n); px[i * 4 + 2] = static_cast<u8>(b / n);
        }
        for (const u32 i : frontier) state[i] = 1;
        for (const u32 i : frontier) around(i, enqueue);
    }
    for (usize i = 0; i < count; ++i) px[i * 4 + 3] = 255;
    return out;
}

/// A última imagem aberta. Arrastar profundidade, chanfro ou cor refaz o objeto
/// a cada 90 ms e não pode decodificar nem traçar de novo. Os pixels só ficam
/// enquanto algum objeto os usa (weak_ptr): não há memória escondida.
struct ImageSourceCache {
    std::string key;
    u32 width = 0, height = 0;
    std::shared_ptr<const std::vector<u8>> alpha;
    std::weak_ptr<const std::vector<u8>> pixels;
    f32 threshold = -1.0f;
    std::shared_ptr<const std::vector<vector::Contour>> contours;
};
std::mutex& image_source_mutex() { static std::mutex m; return m; }
ImageSourceCache& image_source_cache() { static ImageSourceCache c; return c; }

struct ImageSource {
    std::string key;
    u32 width = 0, height = 0;
    std::shared_ptr<const std::vector<u8>> alpha, pixels;
};

bool open_image_source(const std::string& path, u32 maxTextureSize, u64 memoryBudget, ImageSource& out) {
    std::error_code ec;
    const auto file = std::filesystem::u8path(path);
    const auto size = std::filesystem::file_size(file, ec);
    if (ec) return false;
    const auto stamp = std::filesystem::last_write_time(file, ec).time_since_epoch().count();
    out.key = path + "|" + std::to_string(size) + "|" + std::to_string(ec ? 0ll : static_cast<long long>(stamp)) + "|" + std::to_string(maxTextureSize);
    {
        std::lock_guard<std::mutex> lock(image_source_mutex());
        const ImageSourceCache& c = image_source_cache();
        if (c.key == out.key) {
            out.width = c.width; out.height = c.height; out.alpha = c.alpha; out.pixels = c.pixels.lock();
            if (out.pixels) return true;
        }
    }
    Image image;
    if (!load_shape3d_image(path, maxTextureSize, image, memoryBudget)) return false;
    const std::vector<u8>& px = image.pixels();
    const usize count = static_cast<usize>(image.width) * image.height;
    if (count == 0 || px.size() < count * 4) return false;
    auto alpha = std::make_shared<std::vector<u8>>(count);
    for (usize i = 0; i < count; ++i) (*alpha)[i] = px[i * 4 + 3];
    out.width = image.width; out.height = image.height; out.alpha = std::move(alpha);
    out.pixels = bleed_pixels(px, image.width, image.height);
    std::lock_guard<std::mutex> lock(image_source_mutex());
    ImageSourceCache& c = image_source_cache();
    if (c.key != out.key) { c.threshold = -1.0f; c.contours.reset(); }
    c.key = out.key; c.width = out.width; c.height = out.height; c.alpha = out.alpha; c.pixels = out.pixels;
    return true;
}

std::shared_ptr<const std::vector<vector::Contour>> contours_of(const ImageSource& source, f32 threshold) {
    {
        std::lock_guard<std::mutex> lock(image_source_mutex());
        const ImageSourceCache& c = image_source_cache();
        if (c.key == source.key && c.contours && std::fabs(c.threshold - threshold) < 1e-4f) return c.contours;
    }
    vector::AlphaTraceOptions options;
    options.threshold = threshold; options.stride = 1; options.alphaOffset = 0;
    auto traced = std::make_shared<std::vector<vector::Contour>>();
    if (!vector::trace_alpha(source.alpha->data(), source.width, source.height, options, *traced)) return nullptr;
    std::lock_guard<std::mutex> lock(image_source_mutex());
    ImageSourceCache& c = image_source_cache();
    if (c.key == source.key) { c.threshold = threshold; c.contours = traced; }
    return traced;
}

std::shared_ptr<const GeomAsset> build_image_geom(const std::vector<vector::Contour>& contours, u32 width, u32 h, const Image3DSpec& spec, std::string& detail) {
    const f32 height = static_cast<f32>(h), aspect = static_cast<f32>(width) / height;
    std::vector<std::vector<Vec2>> cs;
    cs.reserve(contours.size());
    for (const auto& contour : contours) {
        std::vector<Vec2> ring;
        ring.reserve(contour.pts.size());
        for (Vec2 p : contour.pts) ring.push_back(Vec2{p.x / height - aspect * 0.5f, 0.5f - p.y / height});
        cs.push_back(std::move(ring));
    }
    const std::vector<u32> owners(cs.size(), 0u);
    ContourMeshParams params;
    params.depth = spec.depth; params.bevel = spec.bevel; params.bevelSegments = spec.bevelSegments;
    params.bevelWidth = spec.bevelWidth; params.bevelDepth = spec.bevelDepth; params.bevelRoundness = spec.bevelRoundness;
    // V cresce para baixo na imagem e Y para cima na malha.
    params.explicitUv = true; params.uvMin = Vec2{-aspect * 0.5f, 0.5f}; params.uvSize = Vec2{aspect, -1.0f};
    params.splitBack = true;
    auto mesh = mesh_from_contours(cs, owners, params, detail);
    if (!mesh) return nullptr;
    auto asset = std::make_unique<SceneAsset>();
    asset->materials.resize(4u);
    Mesh mesh0;
    mesh0.name = "Imagem 3D";
    const auto add = [&](const Chunk& chunk, i32 material) {
        if (chunk.empty()) return;
        Primitive p;
        append_chunk(p, chunk);
        p.material = material;
        p.generatedTangents = true;
        for (const Vec3& v : p.positions) p.bounds.add(v);
        mesh0.bounds.add(p.bounds.min); mesh0.bounds.add(p.bounds.max);
        mesh0.primitives.push_back(std::move(p));
    };
    add(mesh->caps, 0); add(mesh->walls, 1); add(mesh->bevels, 2); add(mesh->backs, 3);
    if (mesh0.primitives.empty()) { detail = "imagem sem geometria"; return nullptr; }
    asset->sourceName = "Imagem 3D";
    asset->meshes.push_back(std::move(mesh0));
    scene3d::Node node; node.name = "Imagem 3D"; node.mesh = 0;
    asset->nodes.push_back(node); asset->roots.push_back(0);
    ImportOptions o;
    o.generateLods = false;
    ImportResult fin = finalize_scene_asset(std::move(asset), o);
    if (!fin.ok()) { detail = fin.detail.empty() ? std::string("nao foi possivel finalizar a malha") : fin.detail; return nullptr; }
    auto geom = std::make_shared<GeomAsset>();
    geom->primitives = std::move(fin.asset->meshes[0].primitives);
    geom->bounds = fin.asset->meshes[0].bounds;
    geom->assetBounds = fin.asset->bounds;
    return geom;
}

ImportResult assemble_image3d(std::shared_ptr<const std::vector<u8>> pixels, u32 width, u32 height, const Image3DSpec& spec, std::shared_ptr<const GeomAsset> geom) {
    ImportResult res;
    auto asset = std::make_unique<SceneAsset>();
    asset->sourceName = "Imagem 3D";
    asset->materials.push_back(make_material("frente", spec.front));
    asset->materials.push_back(make_material("lateral", spec.side));
    asset->materials.push_back(make_material("chanfro", spec.bevelMat));
    asset->materials.push_back(make_material("traseira", spec.back));
    Image image;
    image.name = "Imagem 3D";
    image.width = width; image.height = height;
    image.sharedRgba = std::move(pixels);
    image.hasAlpha = false;
    asset->images.push_back(std::move(image));
    asset->materials[0].baseColorTex.image = 0;
    asset->materials[0].baseColorTex.scale = {1, 1};
    asset->materials[0].authoredBaseColorTexture = true;
    asset->bounds = geom->assetBounds;
    Mesh mesh0;
    mesh0.name = asset->sourceName; mesh0.bounds = geom->bounds; mesh0.primitives = geom->primitives;
    asset->meshes.push_back(std::move(mesh0));
    scene3d::Node node; node.name = asset->sourceName; node.mesh = 0;
    asset->nodes.push_back(node); asset->roots.push_back(0);
    res.error = ImportError::None;
    res.asset = std::move(asset);
    return res;
}

} // namespace

void image3d_to_fields(const Image3DSpec& s, f32* v) noexcept {
    const auto region = [](const Text3DMaterial& m, f32* o) { o[0] = m.color.x; o[1] = m.color.y; o[2] = m.color.z; o[3] = m.metallic; o[4] = m.roughness; };
    v[0] = s.depth; v[1] = s.threshold; v[2] = s.bevel ? 1.0f : 0.0f; v[3] = s.bevelWidth; v[4] = s.bevelDepth; v[5] = s.bevelRoundness;
    v[6] = static_cast<f32>(s.bevelSegments); v[7] = s.front.metallic; v[8] = s.front.roughness;
    region(s.side, v + 9); region(s.bevelMat, v + 14); region(s.back, v + 19);
}

void image3d_from_fields(const f32* v, Image3DSpec& s) noexcept {
    const auto region = [](const f32* o, Text3DMaterial& m) { m.color = Vec4{o[0], o[1], o[2], 1.0f}; m.metallic = o[3]; m.roughness = o[4]; };
    s.depth = v[0]; s.threshold = v[1]; s.bevel = v[2] >= 0.5f; s.bevelWidth = v[3]; s.bevelDepth = v[4]; s.bevelRoundness = v[5];
    s.bevelSegments = std::isfinite(v[6]) && v[6] >= 1.0f ? static_cast<u32>(std::min(v[6], 8.0f)) : 1u;
    s.front.metallic = v[7]; s.front.roughness = v[8];
    region(v + 9, s.side); region(v + 14, s.bevelMat); region(v + 19, s.back);
}

bool apply_image3d_material_preset(Image3DSpec& spec, u32 preset) noexcept {
    Text3DSpec look;
    // O Cartoon é um estilo do TEXTO 3D (cel + contorno); a Imagem 3D não o tem.
    if (!apply_text3d_material_preset(look, preset) || look.style != kText3DStyleStandard) return false;
    const Text3DMaterial flat = look.front_material();
    spec.side = look.regionMaterials ? look.side : flat;
    spec.bevelMat = look.regionMaterials ? look.bevelMat : flat;
    spec.back = spec.side;
    return true;
}

bool tint_image3d_sides(Image3DSpec& spec, const std::function<std::string(const std::string&)>& resolvePath, u32 maxTextureSize, u64 memoryBudget) {
    ImageSource source;
    if (!open_image_source(resolvePath ? resolvePath(spec.imagePath) : spec.imagePath, maxTextureSize, memoryBudget, source)) return false;
    u64 r = 0, g = 0, b = 0, n = 0;
    const usize count = static_cast<usize>(source.width) * source.height;
    for (usize i = 0; i < count; i += 3) {
        if ((*source.alpha)[i] < 128) continue;
        r += (*source.pixels)[i * 4]; g += (*source.pixels)[i * 4 + 1]; b += (*source.pixels)[i * 4 + 2]; ++n;
    }
    if (n == 0) return false;
    const f32 k = 1.0f / (255.0f * static_cast<f32>(n));
    const Vec3 mean{static_cast<f32>(r) * k, static_cast<f32>(g) * k, static_cast<f32>(b) * k};
    spec.side.color = Vec4{mean.x * 0.62f, mean.y * 0.62f, mean.z * 0.62f, 1.0f};
    spec.side.metallic = 0.25f; spec.side.roughness = 0.42f;
    spec.bevelMat.color = Vec4{mean.x + (1.0f - mean.x) * 0.45f, mean.y + (1.0f - mean.y) * 0.45f, mean.z + (1.0f - mean.z) * 0.45f, 1.0f};
    spec.bevelMat.metallic = 0.55f; spec.bevelMat.roughness = 0.22f;
    spec.back = spec.side;
    return true;
}

ImportResult build_image3d_from(Image image, const Image3DSpec& spec) {
    ImportResult res;
    const std::vector<u8>& px = image.pixels();
    if (image.width == 0 || image.height == 0 || px.size() < static_cast<usize>(image.width) * image.height * 4) { res.error = ImportError::NoGeometry; res.detail = "imagem vazia"; return res; }
    vector::AlphaTraceOptions options;
    options.threshold = spec.threshold;
    std::vector<vector::Contour> contours;
    if (!vector::trace_alpha(px.data(), image.width, image.height, options, contours)) { res.error = ImportError::NoGeometry; res.detail = "imagem sem area visivel"; return res; }
    auto geom = build_image_geom(contours, image.width, image.height, spec, res.detail);
    if (!geom) { res.error = ImportError::NoGeometry; return res; }
    return assemble_image3d(bleed_pixels(px, image.width, image.height), image.width, image.height, spec, std::move(geom));
}

ImportResult build_image3d(const Image3DSpec& spec, const std::function<std::string(const std::string&)>& resolvePath, u32 maxTextureSize, u64 memoryBudget) {
    ImportResult res;
    ImageSource source;
    if (!open_image_source(resolvePath ? resolvePath(spec.imagePath) : spec.imagePath, maxTextureSize, memoryBudget, source)) {
        res.error = ImportError::FileNotFound;
        res.detail = "imagem ilegivel ou grande demais";
        return res;
    }
    // Só a geometria entra no cache: mexer em cor ou rugosidade não refaz a malha.
    char params[96];
    std::snprintf(params, sizeof(params), "|%.4f|%.3f|%u%.4f/%.4f/%.3f/%u", static_cast<double>(spec.depth), static_cast<double>(spec.threshold), spec.bevel ? 1u : 0u,
                  static_cast<double>(spec.bevelWidth), static_cast<double>(spec.bevelDepth), static_cast<double>(spec.bevelRoundness), spec.bevelSegments);
    const std::string cacheKey = "image3d:" + source.key + params;
    std::shared_ptr<const GeomAsset> geom;
    {
        std::lock_guard<std::mutex> lock(geom_cache_mutex());
        const auto it = geom_cache().find(cacheKey);
        if (it != geom_cache().end()) geom = it->second;
    }
    if (!geom) {
        const auto contours = contours_of(source, spec.threshold);
        if (!contours) { res.error = ImportError::NoGeometry; res.detail = "imagem sem area visivel"; return res; }
        geom = build_image_geom(*contours, source.width, source.height, spec, res.detail);
        if (!geom) { res.error = ImportError::NoGeometry; return res; }
        std::lock_guard<std::mutex> lock(geom_cache_mutex());
        auto& cache = geom_cache();
        if (cache.size() >= kGeomCacheMax) cache.clear();
        cache[cacheKey] = geom;
    }
    return assemble_image3d(std::move(source.pixels), source.width, source.height, spec, std::move(geom));
}

} // namespace aurea::scene3d
