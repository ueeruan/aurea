#version 450
// =============================================================================
//  Aurea / shaders / composite / blend.frag
//
//  Modos de mistura que o blend de hardware não faz (Multiply, Screen, Overlay,
//  Hue...). O destino não pode ser lido pelo próprio alvo, então o renderer
//  faz ping-pong: o passe escreve um alvo NOVO — primeiro a cópia do fundo
//  acumulado, depois este quad — e este shader lê o fundo como textura
//  (`u_dst`, mesmo tamanho do alvo: texelFetch no pixel exato) e devolve a
//  cor FINAL (sem blend de hardware).
//
//  Espaço: o de trabalho do renderer — linear, alfa PRÉ-MULTIPLICADO. A
//  fórmula de mistura B(Cb, Cs) usa as cores RETAS (despré-multiplicadas) e a
//  composição é a do W3C Compositing and Blending:
//
//      co = cs·(1 − ab) + as·ab·B(Cb, Cs) + cb·(1 − as)       (pré-multiplicado)
//      ao = as + ab·(1 − as)
//
//  Onde a camada é transparente (as = 0) sobra o fundo; sobre fundo
//  transparente (ab = 0) sobra a camada — igual ao Normal nas bordas.
//
//  Modo (params.y) = valor de `BlendMode` no C++. 100 = mistura de camada de
//  ajuste: mix(fundo, efeitos-sobre-o-fundo, opacidade).
//
//  params.w = 1: MÁSCARA DE RECORTE (source-atop). O fundo é o grupo da base;
//  a camada só pinta onde ele tem alfa e o alfa do grupo não muda:
//
//      co = as·ab·((1 − ab)·cs + ab·B(Cb, Cs)) + cb·(1 − as)
//      ao = ab
//
//  No Normal: fonte·α_destino + destino·(1 − α_fonte).
//
//  As fórmulas que supõem cor em [0,1] (Screen, Overlay, Dodge, Burn, luz...)
//  recebem as cores presas em [0,1]; as que valem para HDR (Add, Multiply,
//  Darken, Lighten, Difference, Subtract) usam o valor linear inteiro.
//  Luminância dos não separáveis: Rec.709 linear (o espaço de trabalho), não
//  os pesos 0.3/0.59/0.11 do W3C (que são para sRGB com gama).
//
//  Omega aparência (P1-5), os cinco modos que entraram em 2026-10-26:
//    24 Cor mais escura  B(b,s) = lum(s) < lum(b) ? s : b   (cor inteira; HDR ok)
//    25 Cor mais clara   B(b,s) = lum(s) > lum(b) ? s : b
//    26 Luz linear       B = clamp(b + 2s − 1, 0, 1)
//    27 Luz pontual      B = s ≤ ½ ? min(b, 2s) : max(b, 2s − 1)
//    28 Sobreposição suave (definição do AUREA; a da referência não foi
//       comprovada): B = (1 − 2s)·b² + 2s·b — a "luz suave" contínua (Pegtop):
//       s = 0 → b², s = ½ → b, s = 1 → b·(2 − b), sem quebra em ½.
//
//  AE compositing (2026-11-10). O After Effects é só a especificação de
//  comportamento; as contas abaixo são do AUREA:
//    29 Estêncil luma     co = cb·L, L = clamp(lum(src pré-mult.), 0, 1)
//                         (o Mask com a luminância no lugar do alfa)
//    30 Silhueta luma     co = cb·(1 − L)
//    31 Dissolver         o pixel da camada aparece INTEIRO (alfa 1, cor reta)
//                         quando ruído(pixel, semente) < αs; senão fica o fundo.
//                         Semente = params.z (fixa por camada)
//    32 Dissolver dançante o mesmo, com a semente refeita a cada quadro
//    33 Mistura forte     B = b + s ≥ 1 ? 1 : 0 por canal
//    34 Superexp. de cor clássica  B = s ≤ 0 ? 0 : clamp(1 − (1 − b)/s, 0, 1)
//    35 Subexp. de cor clássica    B = s ≥ 1 ? 1 : clamp(b/(1 − s), 0, 1)
//       (sem os casos de borda do moderno: b = 1 no Burn e b = 0 no Dodge)
//    36 Diferença clássica |b − s| com b e s presos em [0,1]
//    37 Adição de alfa    "disjunta": co = cs·αs + cb·αb·min(1, (1 − αs)/αb),
//                         αo = min(1, αs + αb). Duas bordas suavizadas que se
//                         encostam somam alfa 1 (sem a costura do "sobre")
//    38 Luminescente pré-mult.  co = src.rgb + dst.rgb·(1 − αs) SEM tirar o
//                         pré-multiplicado: a cor acima do alfa (brilho sobre
//                         alfa 0) entra somada, em vez de sumir na divisão
//
//  PRESERVAR TRANSPARÊNCIA (o T do AE) chega com o mesmo params.w = 1: é o
//  source-atop do recorte, mas com o fundo = tudo o que já foi composto
//  abaixo. O alfa do resultado é o do fundo; a camada só pinta onde ele existe.
// =============================================================================
#include "../common/bindings.glsl"

layout(push_constant) uniform Push {
    mat4 clipFromLayer;
    vec4 region;
    vec4 uvRect;
    vec4 params;   // x = opacidade, y = modo, z = ajuste com máscara, w = recorte (source-atop)
} pc;

layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 o_color;

layout(set = 0, binding = AUREA_TEX0) uniform sampler2D u_src;
layout(set = 0, binding = AUREA_TEX1) uniform sampler2D u_dst;

#include "../common/blend_modes.glsl"

const int kAdjustMix = 100;

// Ruído do Dissolver: hash inteiro (pcg3d) do pixel do alvo e da semente, em
// [0, 1). A mesma conta em tests/test_gpu.cpp (dissolve_noise).
float dissolve_noise(uvec2 px, uint seed) {
    uvec3 v = uvec3(px, seed) * 1664525u + 1013904223u;
    v.x += v.y * v.z; v.y += v.z * v.x; v.z += v.x * v.y;
    v ^= v >> 16u;
    v.x += v.y * v.z; v.y += v.z * v.x; v.z += v.x * v.y;
    return float(v.x >> 8u) * (1.0 / 16777216.0);
}
void main() {
    const vec4 dst = texelFetch(u_dst, ivec2(gl_FragCoord.xy), 0);
    const int mode = int(pc.params.y + 0.5);
    if (mode >= kAdjustMix) {
        // `u_src` é o próprio fundo com os efeitos da camada de ajuste: a
        // opacidade é o peso entre o fundo e ele (não um "over"). 100 + modo:
        // o ajustado entra sobre o fundo pelo modo de mistura da camada.
        // Com máscara (params.z) o ajustado chega recortado: entra "sobre" o
        // fundo, que fica intacto fora da máscara (antes recortava a imagem).
        const int m = mode - kAdjustMix;
        const vec4 fx = texture(u_src, v_uv);
        vec4 adj = fx;
        if (m != 0 || pc.params.z > 0.5) {
            const vec3 fs = fx.a > 1e-6 ? fx.rgb / fx.a : vec3(0.0);
            const vec3 fb = dst.a > 1e-6 ? dst.rgb / dst.a : vec3(0.0);
            adj = vec4(fx.rgb * (1.0 - dst.a) + fx.a * dst.a * blend(m, fb, fs) + dst.rgb * (1.0 - fx.a),
                       fx.a + dst.a * (1.0 - fx.a));
        }
        o_color = mix(dst, adj, pc.params.x);
        return;
    }
    const vec4 src = texture(u_src, v_uv) * pc.params.x;
    // Máscara / Excluir: a camada não pinta cor nenhuma, só o alfa dela
    // (com a opacidade) recorta o fundo. Fora do quad da camada o renderer
    // não copia o fundo no Mask (fica transparente) e copia no Exclude.
    if (mode == kMask)    { o_color = dst * src.a; return; }
    if (mode == kExclude) { o_color = dst * (1.0 - src.a); return; }
    // Estêncil/Silhueta luma: a luminância da cor PRÉ-multiplicada já traz o alfa.
    if (mode == kStencilLuma)    { o_color = dst * clamp(lum(src.rgb), 0.0, 1.0); return; }
    if (mode == kSilhouetteLuma) { o_color = dst * (1.0 - clamp(lum(src.rgb), 0.0, 1.0)); return; }
    const float as = src.a, ab = dst.a;
    if (mode == kDissolve || mode == kDancingDissolve) {
        const float n = dissolve_noise(uvec2(gl_FragCoord.xy), uint(max(pc.params.z, 0.0) + 0.5));
        const bool shown = as > 0.0 && n < as;
        const vec3 straight = as > 1e-6 ? src.rgb / as : vec3(0.0);
        if (pc.params.w > 0.5) { o_color = shown ? vec4(straight * ab, ab) : dst; return; }
        o_color = shown ? vec4(straight, 1.0) : dst;
        return;
    }
    if (mode == kLuminescentPremul && pc.params.w <= 0.5) {
        o_color = vec4(src.rgb + dst.rgb * (1.0 - as), min(1.0, as + ab * (1.0 - as)));
        return;
    }
    if (mode == kAlphaAdd && pc.params.w <= 0.5) {
        const float keep = ab > 1e-6 ? min(1.0, (1.0 - as) / ab) : 0.0;
        o_color = vec4(src.rgb + dst.rgb * keep, min(1.0, as + ab));
        return;
    }
    const vec3 cs = as > 1e-6 ? src.rgb / as : vec3(0.0);
    const vec3 cb = ab > 1e-6 ? dst.rgb / ab : vec3(0.0);
    const vec3 B = blend(mode, cb, cs);
    if (pc.params.w > 0.5) {
        o_color = vec4(as * ab * ((1.0 - ab) * cs + ab * B) + dst.rgb * (1.0 - as), ab);
        return;
    }
    o_color = vec4(src.rgb * (1.0 - ab) + as * ab * B + dst.rgb * (1.0 - as),
                   as + ab * (1.0 - as));
}
