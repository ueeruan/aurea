// =============================================================================
//  Aurea / shaders / scene3d / pbr / pbr_lobes.glsl
//
//  Lóbulos do material avançado (AUREA_ADV): só entram no shader de um objeto
//  que os usa — o pbr.frag de sempre não paga nada.
//
//   · tecido (sheen): distribuição "Charlie" (Estevez e Kulla, 2017) com a
//     visibilidade de Neubelt e Pettineo; o albedo direcional sai de um ajuste
//     próprio da integral numérica (erro médio 0,005);
//   · iridescência de filme fino: Belcour e Barla (2017), as equações e as
//     constantes de sensibilidade espectral publicadas no artigo e no
//     KHR_materials_iridescence;
//   · oclusão com cor (vários rebotes): Jimenez et al. (2016);
//   · vidro: atravessa um sólido convexo (a normal de saída é a de entrada
//     refletida ao longo do raio — exata na esfera).
// =============================================================================
#ifndef AUREA_PBR_LOBES_GLSL
#define AUREA_PBR_LOBES_GLSL

float sheen_distribution(float NdotH, float alpha) {
    float inv = 1.0 / max(alpha, 1e-3);
    float sin2 = max(1.0 - NdotH * NdotH, 1e-4);
    return (2.0 + inv) * pow(sin2, 0.5 * inv) / (2.0 * PI);
}

float sheen_visibility(float NdotL, float NdotV) {
    return 0.25 / max(NdotL + NdotV - NdotL * NdotV, 1e-4);
}

// Fração da luz que a penugem devolve numa vista (integral no hemisfério).
float sheen_albedo(float x, float rough) {
    float r = clamp(rough, 0.3, 1.0);
    float e = 0.8564 + r * (-2.299 + r * (0.4472 + r * 0.5485))
            + x * (-7.4563 + r * (11.6614 - 6.7883 * r) + x * (1.1488 + 1.6779 * r - 1.8825 * x));
    return clamp(exp(e), 0.0, 1.0);
}

vec3 film_sensitivity(float opd, float shift) {
    float phase = 2.0 * PI * opd * 1.0e-9;
    float p2 = phase * phase;
    vec3 xyz = vec3(5.4856e-13, 4.4201e-13, 5.2481e-13) * sqrt(2.0 * PI * vec3(4.3278e+09, 9.3046e+09, 6.6121e+09))
             * cos(vec3(1.6810e+06, 1.7953e+06, 2.2084e+06) * phase + shift) * exp(-p2 * vec3(4.3278e+09, 9.3046e+09, 6.6121e+09));
    xyz.x += 9.7470e-14 * sqrt(2.0 * PI * 4.5282e+09) * cos(2.2399e+06 * phase + shift) * exp(-4.5282e+09 * p2);
    xyz /= 1.0685e-7;
    return vec3(dot(xyz, vec3(3.2404542, -1.5371385, -0.4985314)), dot(xyz, vec3(-0.9692660, 1.8760108, 0.0415560)),
                dot(xyz, vec3(0.0556434, -0.2040259, 1.0572252)));
}

// Reflectância de um filme de IOR `film` e espessura `nm` sobre a base `f0`.
vec3 film_fresnel(float cosine, float film, float nm, vec3 f0) {
    // Filme fino demais some aos poucos (sem borda seca na espessura zero).
    float ior = mix(1.0, film, smoothstep(0.0, 30.0, nm));
    float cos2Sq = 1.0 - (1.0 - cosine * cosine) / (ior * ior);
    if (cos2Sq <= 0.0) return vec3(1.0);
    float cos2 = sqrt(cos2Sq);
    float r0 = (ior - 1.0) / (ior + 1.0);
    r0 *= r0;
    float R12 = r0 + (1.0 - r0) * fresnel_weight(cosine);
    float T121 = 1.0 - R12;
    vec3 root = sqrt(clamp(f0, 0.0, 0.9999));
    vec3 baseIor = (1.0 + root) / max(1.0 - root, vec3(1e-4));
    vec3 r1 = (baseIor - ior) / (baseIor + ior);
    r1 *= r1;
    vec3 R23 = r1 + (1.0 - r1) * fresnel_weight(cos2);
    vec3 shift = vec3(PI) + PI * vec3(lessThan(baseIor, vec3(ior)));
    vec3 R123 = clamp(R12 * R23, 1e-5, 0.9999);
    vec3 r123 = sqrt(R123);
    vec3 Rs = T121 * T121 * R23 / (1.0 - R123);
    vec3 sum = R12 + Rs;
    vec3 Cm = Rs - T121;
    float opd = 2.0 * ior * nm * cos2;
    for (int m = 1; m <= 2; ++m) {
        Cm *= r123;
        vec3 even = film_sensitivity(float(m) * opd, float(m) * PI);
        vec3 odd = film_sensitivity(float(m) * opd, float(m) * 2.0 * PI);
        sum += Cm * 2.0 * mix(even, odd, vec3(greaterThan(shift, vec3(1.5 * PI))));
    }
    return clamp(sum, 0.0, 1.0);
}

// A cavidade clara devolve luz: o canto de um objeto claro não fica cinza-morto.
vec3 colored_occlusion(float ao, vec3 albedo) {
    vec3 a = 2.0404 * albedo - 0.3324, b = -4.7951 * albedo + 0.6417, c = 2.7552 * albedo + 0.6903;
    return max(vec3(ao), ((ao * a + b) * ao + c) * ao);
}

// Raio que entra em P por N com IOR `ior`, cruza `depth` (a espessura no meio)
// e sai: ponto de saída, direção de saída e caminho por dentro.
void through_solid(vec3 P, vec3 N, vec3 V, float ior, float depth, out vec3 exitPoint, out vec3 exitDir, out float path) {
    if (depth <= 0.0) {   // parede fina: entra e sai na mesma direção
        exitPoint = P; exitDir = -V; path = 0.0;
        return;
    }
    vec3 inside = refract(-V, N, 1.0 / max(ior, 1.0));
    float drop = max(-dot(N, inside), 0.05);
    path = depth * drop;
    exitPoint = P + inside * path;
    vec3 Nout = N + 2.0 * drop * inside;
    vec3 leaving = refract(inside, -normalize(Nout), max(ior, 1.0));
    exitDir = dot(leaving, leaving) < 1e-6 ? inside : leaving;
}

#endif
