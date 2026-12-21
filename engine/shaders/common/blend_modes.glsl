// =============================================================================
//  Aurea / shaders / common / blend_modes.glsl
//
//  As fórmulas B(Cb, Cs) dos modos de mesclagem do motor, num lugar só:
//  `blend(modo, fundo, camada)` em cor linear RETA, com o modo = valor de
//  `BlendMode` (Types.hpp). Saíram de composite/blend.frag sem mudar uma conta
//  (o cabeçalho de lá documenta cada modo); quem compõe é que decide o "sobre"
//  pré-multiplicado e os modos que não são fórmula de cor (Máscara, Estêncil,
//  Dissolver, Adição de alfa, Luminescente).
//
//  Usam: composite/blend.frag (camadas) e effects/ae_two_layer.frag (o efeito
//  Compor com o original, 1.2.5) — o mesmo modo dá o mesmo pixel nos dois.
// =============================================================================
#ifndef AUREA_BLEND_MODES_GLSL
#define AUREA_BLEND_MODES_GLSL

const int kAdd = 1, kSubtract = 2, kMultiply = 3, kScreen = 4, kOverlay = 5, kDarken = 6, kLighten = 7,
          kColorDodge = 8, kColorBurn = 9, kHardLight = 10, kSoftLight = 11, kDifference = 12,
          kExclusion = 13, kHue = 14, kSaturation = 15, kColor = 16, kLuminosity = 17,
          // Os quatro do editor antigo (ver BlendMode em Types.hpp).
          kDivide = 18, kVividLight = 19, kLinearDodge = 20, kLinearBurn = 21,
          // Máscara da referência: recorte Porter-Duff do fundo pela camada.
          kMask = 22, kExclude = 23,
          // Omega aparência (P1-5).
          kDarkerColor = 24, kLighterColor = 25, kLinearLight = 26, kPinLight = 27, kSoftOverlay = 28,
          // AE compositing.
          kStencilLuma = 29, kSilhouetteLuma = 30, kDissolve = 31, kDancingDissolve = 32, kHardMix = 33,
          kClassicColorBurn = 34, kClassicColorDodge = 35, kClassicDifference = 36, kAlphaAdd = 37,
          kLuminescentPremul = 38;

const vec3 kLuma = vec3(0.2126, 0.7152, 0.0722);

float dodge(float b, float s) {
    if (b <= 0.0) return 0.0;
    if (s >= 1.0) return 1.0;
    return min(1.0, b / (1.0 - s));
}
float burn(float b, float s) {
    if (b >= 1.0) return 1.0;
    if (s <= 0.0) return 0.0;
    return 1.0 - min(1.0, (1.0 - b) / s);
}
vec3 hard_light(vec3 b, vec3 s) {
    const vec3 mul = b * (2.0 * s);
    const vec3 s2 = 2.0 * s - 1.0;
    const vec3 scr = b + s2 - b * s2;
    return mix(scr, mul, lessThanEqual(s, vec3(0.5)));
}
vec3 soft_light(vec3 b, vec3 s) {
    const vec3 d = mix(sqrt(b), ((16.0 * b - 12.0) * b + 4.0) * b, lessThanEqual(b, vec3(0.25)));
    const vec3 lo = b - (1.0 - 2.0 * s) * b * (1.0 - b);
    const vec3 hi = b + (2.0 * s - 1.0) * (d - b);
    return mix(hi, lo, lessThanEqual(s, vec3(0.5)));
}

// Vivid Light: abaixo de meio-cinza é um Color Burn com o dobro do peso,
// acima é um Color Dodge com o resto. O `burn`/`dodge` já tratam os extremos.
vec3 vivid_light(vec3 b, vec3 s) {
    const vec3 lo = vec3(burn(b.r, 2.0 * s.r), burn(b.g, 2.0 * s.g), burn(b.b, 2.0 * s.b));
    const vec3 hi = vec3(dodge(b.r, 2.0 * s.r - 1.0), dodge(b.g, 2.0 * s.g - 1.0),
                         dodge(b.b, 2.0 * s.b - 1.0));
    return mix(hi, lo, lessThanEqual(s, vec3(0.5)));
}
// Divide: o inverso do Multiply. Sobre preto não há resposta (a divisão
// estoura), e o que o Photoshop devolve ali é branco — o mesmo aqui.
vec3 divide(vec3 b, vec3 s) {
    return vec3(s.r <= 1e-6 ? 1.0 : min(b.r / s.r, 1.0),
                s.g <= 1e-6 ? 1.0 : min(b.g / s.g, 1.0),
                s.b <= 1e-6 ? 1.0 : min(b.b / s.b, 1.0));
}

// Exclusão na cor CODIFICADA (sRGB), como o AE/Photoshop em 8/16 bits: a
// fórmula B + S − 2·B·S é uma inversão parcial, e inverter o valor LINEAR
// lavava a imagem (branco por cima de uma foto dava quase branco em vez do
// negativo; só os tons mais claros do fundo apareciam — beta 2140, "usa só
// algumas cores"). Entra e sai do espaço de trabalho linear.
float srgb_enc1(float c) { return c <= 0.0031308 ? c * 12.92 : 1.055 * pow(c, 1.0 / 2.4) - 0.055; }
float srgb_dec1(float c) { return c <= 0.04045 ? c / 12.92 : pow((c + 0.055) / 1.055, 2.4); }
vec3 srgb_enc(vec3 c) { return vec3(srgb_enc1(c.r), srgb_enc1(c.g), srgb_enc1(c.b)); }
vec3 srgb_dec(vec3 c) { return vec3(srgb_dec1(c.r), srgb_dec1(c.g), srgb_dec1(c.b)); }
vec3 exclusion(vec3 b, vec3 s) {
    const vec3 eb = srgb_enc(b), es = srgb_enc(s);
    return srgb_dec(clamp(eb + es - 2.0 * eb * es, 0.0, 1.0));
}

float lum(vec3 c) { return dot(c, kLuma); }

vec3 clip_color(vec3 c) {
    const float l = lum(c);
    const float n = min(c.r, min(c.g, c.b));
    const float x = max(c.r, max(c.g, c.b));
    if (n < 0.0) c = l + (c - l) * l / max(l - n, 1e-6);
    if (x > 1.0) c = l + (c - l) * (1.0 - l) / max(x - l, 1e-6);
    return c;
}
vec3 set_lum(vec3 c, float l) { return clip_color(c + (l - lum(c))); }
float sat(vec3 c) { return max(c.r, max(c.g, c.b)) - min(c.r, min(c.g, c.b)); }
vec3 set_sat(vec3 c, float s) {
    // W3C: o maior canal vira s, o menor 0, o do meio proporcional.
    const float mx = max(c.r, max(c.g, c.b));
    const float mn = min(c.r, min(c.g, c.b));
    const float range = mx - mn;
    if (range <= 1e-6) return vec3(0.0);
    return (c - mn) * (s / range);
}

vec3 blend(int mode, vec3 b, vec3 s) {
    switch (mode) {
        case kAdd:         return b + s;   // HDR: sem teto (a soma de luz)
        case kSubtract:    return max(b - s, vec3(0.0));
        case kMultiply:    return b * s;
        case kDarken:      return min(b, s);
        case kLighten:     return max(b, s);
        case kDifference:  return abs(b - s);
        case kLinearDodge: return min(b + s, vec3(1.0));       // o Add preso em 1
        case kLinearBurn:  return max(b + s - 1.0, vec3(0.0)); // o inverso do Linear Dodge
        // Omega aparência: escolhem a cor INTEIRA pela luminância (sem misturar canais).
        case kDarkerColor:  return lum(s) < lum(b) ? s : b;
        case kLighterColor: return lum(s) > lum(b) ? s : b;
        default: break;
    }
    b = clamp(b, 0.0, 1.0);
    s = clamp(s, 0.0, 1.0);
    switch (mode) {
        case kDivide:     return divide(b, s);
        case kVividLight: return vivid_light(b, s);
        case kScreen:     return b + s - b * s;
        case kOverlay:    return hard_light(s, b);
        case kColorDodge: return vec3(dodge(b.r, s.r), dodge(b.g, s.g), dodge(b.b, s.b));
        case kColorBurn:  return vec3(burn(b.r, s.r), burn(b.g, s.g), burn(b.b, s.b));
        case kHardLight:  return hard_light(b, s);
        case kSoftLight:  return soft_light(b, s);
        case kExclusion:  return exclusion(b, s);   // b e s já presos em [0,1]
        case kHue:        return set_lum(set_sat(s, sat(b)), lum(b));
        case kSaturation: return set_lum(set_sat(b, sat(s)), lum(b));
        case kColor:      return set_lum(s, lum(b));
        case kLuminosity: return set_lum(b, lum(s));
        // Omega aparência (P1-5).
        case kLinearLight: return clamp(b + 2.0 * s - 1.0, 0.0, 1.0);
        case kPinLight:    return mix(max(b, 2.0 * s - 1.0), min(b, 2.0 * s), lessThanEqual(s, vec3(0.5)));
        case kSoftOverlay: return (1.0 - 2.0 * s) * b * b + 2.0 * s * b;
        // AE compositing.
        case kHardMix:     return step(vec3(1.0), b + s);
        case kClassicColorBurn:
            return vec3(s.r <= 0.0 ? 0.0 : clamp(1.0 - (1.0 - b.r) / s.r, 0.0, 1.0),
                        s.g <= 0.0 ? 0.0 : clamp(1.0 - (1.0 - b.g) / s.g, 0.0, 1.0),
                        s.b <= 0.0 ? 0.0 : clamp(1.0 - (1.0 - b.b) / s.b, 0.0, 1.0));
        case kClassicColorDodge:
            return vec3(s.r >= 1.0 ? 1.0 : clamp(b.r / (1.0 - s.r), 0.0, 1.0),
                        s.g >= 1.0 ? 1.0 : clamp(b.g / (1.0 - s.g), 0.0, 1.0),
                        s.b >= 1.0 ? 1.0 : clamp(b.b / (1.0 - s.b), 0.0, 1.0));
        case kClassicDifference: return abs(b - s);
        default:          return s;   // modo desconhecido: Normal
    }
}

#endif
