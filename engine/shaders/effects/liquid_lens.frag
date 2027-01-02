#version 450
// =============================================================================
//  Liquid Glass — a lente.
//
//  Modelo próprio: uma placa de vidro com o miolo plano e a borda em perfil de
//  superelipse. A distância até a borda dá a altura e a inclinação da
//  superfície; a lei de Snell dá quanto o raio vertical anda para dentro até
//  tocar a imagem de baixo. Perto da borda esse desvio passa da espessura do
//  chanfro e a imagem aparece espelhada e comprimida, como num vidro grosso.
//  Por cima: o tom que acompanha a luz do fundo, o fio de luz na borda e a
//  sombra. A forma vem de retângulos de canto contínuo (e da união suave de
//  dois) ou de um campo de distância pronto (máscara, texto, forma).
// =============================================================================
#include "../common/bindings.glsl"
#include "../common/color.glsl"
layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 o_color;
layout(set = 0, binding = AUREA_TEX0) uniform sampler2D u_source;
layout(set = 0, binding = AUREA_TEX1) uniform sampler2D u_soft;    // desfoque leve
layout(set = 0, binding = AUREA_TEX2) uniform sampler2D u_frost;   // desfoque do miolo
layout(set = 0, binding = AUREA_TEX3) uniform sampler2D u_wide;    // luz do fundo
layout(set = 0, binding = AUREA_TEX4) uniform sampler2D u_field;   // distância (nítida, macia)
layout(set = 0, binding = AUREA_TEX5) uniform sampler2D u_mask;    // a forma em resolução cheia
layout(set = 0, binding = AUREA_PARAMS, std140) uniform Params {
    vec4 region;      // a imagem (px da camada)
    vec4 soft;        // a parte dela que os desfoques cobrem
    vec4 shapeA;      // centro, meia caixa
    vec4 shapeB;
    vec4 form;        // raio A, raio B, junção, 0 uma / 1 duas / 2 campo pronto
    vec4 optics;      // espessura da borda, desvio, dispersão, passo do gradiente
    vec4 look;        // fio de luz, tom, vibração, sombra
    vec4 light;       // direção de onde vem a luz, px de referência, transparente
    vec4 tint;        // cor codificada, quantidade
    vec4 frame;       // mistura, lado menor, px por texel, a distância já é a borda
    vec4 maskX;       // px da camada -> uv da forma
    vec4 maskY;
    vec4 maskPick;    // canal da cobertura
} p;

float rounded(vec2 q, vec4 shape, float radius) {
    vec2 halfSize = shape.zw;
    float small = min(halfSize.x, halfSize.y);
    float r = min(radius, small);
    // Canto contínuo: a curva começa antes e o expoente sobe; quando o raio
    // toma a altura inteira (cápsula, círculo) volta a ser um arco.
    float wide = min(r * 1.28, small);
    float n = 2.0 + 0.7 * (1.0 - clamp((1.28 * r - small) / max(0.28 * r, 1e-3), 0.0, 1.0));
    vec2 e = abs(q - shape.xy) - halfSize + wide;
    if (e.x <= 0.0 || e.y <= 0.0) return max(e.x, e.y) - wide;
    e += 1e-4;
    float top = max(e.x, e.y);
    vec2 u = e / top;
    float len = pow(pow(u.x, n) + pow(u.y, n), 1.0 / n);
    vec2 g = pow(u / len, vec2(n - 1.0));
    return (len * top - wide) / max(length(g), 0.5);
}
float field_at(vec2 q, int channel) {
    vec2 uv = (q - p.region.xy) / p.region.zw;
    vec2 inside = clamp(uv, vec2(0.0), vec2(1.0));
    vec2 d = textureLod(u_field, inside, 0.0).xy;
    // Fora da imagem a distância continua crescendo.
    return (channel == 0 ? d.x : d.y) + length((uv - inside) * p.region.zw);
}
float shape_at(vec2 q, int channel) {
    if (p.form.w > 1.5) return field_at(q, channel);
    float d = rounded(q, p.shapeA, p.form.x);
    if (p.form.w > 0.5) {
        float other = rounded(q, p.shapeB, p.form.y);
        float h = max(p.form.z - abs(d - other), 0.0) / max(p.form.z, 1e-3);
        d = min(d, other) - h * h * p.form.z * 0.25;
    }
    return d;
}
vec4 source_at(vec2 q) { return textureLod(u_source, (q - p.region.xy) / p.region.zw, 0.0); }
// m: 0 = nítido, 0,5 = leve, 1 = o desfoque do miolo.
vec4 behind(vec2 q, float m) {
    vec2 uv = (q - p.soft.xy) / p.soft.zw;
    vec4 mid = textureLod(u_soft, uv, 0.0);
    return m < 0.5 ? mix(source_at(q), mid, m * 2.0) : mix(mid, textureLod(u_frost, uv, 0.0), m * 2.0 - 1.0);
}
vec3 plain(vec4 c) { return c.a > 1e-4 ? c.rgb / c.a : vec3(0.0); }
float luma(vec3 c) { return dot(c, vec3(0.2126, 0.7152, 0.0722)); }
float bump(float x) { return exp(-x * x); }

void main() {
    vec2 q = p.region.xy + v_uv * p.region.zw;
    vec4 original = textureLod(u_source, v_uv, 0.0);
    float S = p.frame.y, pixel = p.frame.z;
    float d = shape_at(q, 0);
    float reach = 0.13 * S;
    if (d > reach) { o_color = original; return; }

    float clear = p.light.w;
    vec4 wide4 = textureLod(u_wide, (q - p.soft.xy) / p.soft.zw, 0.0);
    float around = linear_to_srgb1(max(luma(plain(wide4)), 0.0));

    // Cobertura: a distância, ou a própria forma quando ela vem de fora.
    float cover = clamp(0.5 - d / pixel, 0.0, 1.0);
    if (p.form.w > 1.5 && p.frame.w < 0.5) {
        vec2 uv = vec2(dot(p.maskX.xyz, vec3(q, 1.0)), dot(p.maskY.xyz, vec3(q, 1.0)));
        vec2 ok = step(vec2(0.0), uv) * step(uv, vec2(1.0));
        cover = clamp(dot(textureLod(u_mask, uv, 0.0), p.maskPick) * ok.x * ok.y, 0.0, 1.0);
    }

    vec4 result = original;
    if (p.look.w > 0.0 && cover < 1.0) {
        float fall = max(shape_at(q - vec2(0.0, 0.012 * S), 1) + 0.008 * S, 0.0) / (0.03 * S);
        float shade = exp(-pow(fall, 1.35)) * (0.10 + 0.22 * smoothstep(0.35, 0.95, around)) * p.look.w;
        shade = clamp(shade, 0.0, 0.9) * (1.0 - smoothstep(0.8 * reach, reach, d));
        result = vec4(original.rgb * (1.0 - shade), original.a + (1.0 - original.a) * shade);
    }
    if (cover <= 0.0) { o_color = mix(original, result, p.frame.x); return; }

    // A superfície: normal no plano (macia, para não marcar os encontros) e perfil.
    float e = p.optics.w;
    vec2 slope = vec2(shape_at(q + vec2(e, 0.0), 1) - shape_at(q - vec2(e, 0.0), 1),
                      shape_at(q + vec2(0.0, e), 1) - shape_at(q - vec2(0.0, e), 1));
    float steep = max(length(slope), 1e-4);
    vec2 normal = slope / steep;
    float firm = clamp(steep / (2.0 * e), 0.0, 1.0);
    float T = p.optics.x;
    float depth = p.form.w > 1.5 ? shape_at(q, 1) : d;
    float t = clamp(-depth / T, 0.0, 1.0), u = 1.0 - t;
    float body = max(1.0 - u * u * u, 1e-3);
    float height = pow(body, 1.0 / 3.0);
    float rise = 0.9 * u * u * height / body;
    // tan(entrada - saída) com índice 1,5.
    float sine = rise / sqrt(1.0 + rise * rise) / 1.5;
    float bent = sine / sqrt(1.0 - sine * sine);
    float path = (rise - bent) / (1.0 + rise * bent) * (1.6 + 0.9 * height) * T * p.optics.y * firm;

    float blurred = 0.25 + 0.75 * smoothstep(0.0, 1.0, t);
    vec2 at = q - normal * path;
    vec4 glass = behind(at, blurred);
    float split = 0.05 * p.optics.z * u;
    vec3 color = plain(glass);
    if (split * path > 0.05 * pixel) {
        color.r = plain(behind(q - normal * path * (1.0 + split), blurred)).r;
        color.b = plain(behind(q - normal * path * (1.0 - split), blurred)).b;
    }
    color = max(color, vec3(0.0));
    float peak = max(1.0, max(color.r, max(color.g, color.b)));
    vec3 c = linear_to_srgb(color);

    // Vibração e tom: claro sobre claro, escuro sobre escuro, sem degrau.
    float l = linear_to_srgb1(luma(color));
    c = l + (c - l) * (1.0 + mix(0.38, 0.12, clear) * p.look.z);
    float tone = mix(0.15, 0.99, smoothstep(0.30, 0.72, around));
    float veil = clamp(mix(0.30, 0.05, clear) * p.look.y, 0.0, 0.95);
    c = mix(vec3(tone), c, glass.a);
    c += (tone - c) * veil;
    c *= 1.0 - 0.06 * clear * smoothstep(0.5, 1.0, around);
    c = mix(c, p.tint.rgb * (0.55 + 0.45 * l), p.tint.a);
    float alpha = glass.a + (1.0 - glass.a) * clamp(veil + p.tint.a, 0.0, 1.0);

    // O fio de luz acompanha a curva: forte do lado da luz, reflexo no oposto.
    float facing = dot(normal, p.light.xy);
    float lit = pow(max(facing, 0.0), 1.6), back = pow(max(-facing, 0.0), 2.2);
    float line = 1.5 * p.light.z + 0.35 * pixel;
    float hair = smoothstep(-2.2 * line, -0.6 * line, d);
    float halo = 1.0 - smoothstep(0.0, 1.0, -depth / (0.55 * T));
    halo *= halo;
    float seam = bump((-d - 2.6 * line) / (1.8 * line));
    c *= 1.0 - clamp(0.16 * smoothstep(0.35, 0.9, around) * (1.0 - 0.5 * lit) * seam * p.look.x, 0.0, 0.6);
    float shine = hair * (0.13 + 0.87 * lit + 0.55 * back) + halo * (0.05 + 0.23 * lit + 0.13 * back);
    shine = clamp(shine * firm * p.look.x, 0.0, 1.0);
    c += max(clamp(0.82 + 0.3 * c, 0.0, 1.0) - c, 0.0) * shine;
    alpha = max(alpha, shine);

    vec3 lit3 = min(srgb_to_linear(max(c, vec3(0.0))), vec3(peak));
    vec4 pane = vec4(lit3 * alpha, alpha);
    o_color = mix(original, mix(result, pane, cover), p.frame.x);
}
