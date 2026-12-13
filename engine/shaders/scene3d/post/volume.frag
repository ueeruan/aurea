#version 450
// =============================================================================
//  Aurea / shaders / scene3d / post / volume.frag
//
//  Neblina volumétrica com raios de luz (0.4.6, "realismo nível Blender").
//  Meia resolução. Para cada pixel, percorre o raio da câmera até o objeto
//  (profundidade do pré-passe, Z reverso) em `cfg.w` passos com deslocamento
//  por pixel (IGN). Em cada passo a neblina absorve (Beer-Lambert) e espalha:
//    - a luz do sol, SÓ onde o mapa de sombra diz que o sol chega — entre
//      galhos e frestas isso vira os feixes ("god rays") — com a fase de
//      Henyey-Greenstein (forte olhando para o sol);
//    - a luz ambiente (cor da neblina), uniforme.
//  A neblina de solo cai exponencialmente acima da altura base. Com luz
//  uniforme ao longo do raio, a integral é exata e dispensa a marcha.
//  Saída: RGB = luz espalhada (linear, mesma escala da cena), A = transmissão.
// =============================================================================
#include "../../common/bindings.glsl"

layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 o_vol;

layout(set = 0, binding = AUREA_TEX0) uniform sampler2D t_depth;    // pré-passe (Z reverso), meia res
layout(set = 0, binding = AUREA_TEX1) uniform sampler2D t_shadow;   // mapa de sombra cru (Z comum)

layout(set = 0, binding = AUREA_PARAMS, std140) uniform Params {
    mat4 worldFromClip;   // inversa de viewProj (com a transformação da imagem)
    mat4 shadowMatrix;    // (uv, profundidade) do mapa ← mundo
    vec4 camera;          // xyz posição; w = distância máxima da marcha (céu)
    vec4 sun;             // xyz direção PARA o sol; w = 1 com mapa de sombra
    vec4 sunColor;        // rgb cor × intensidade do sol; w = força dos raios
    vec4 fog;             // rgb cor da neblina (luz ambiente espalhada); w = densidade (por px do mundo)
    vec4 cfg;             // x = anisotropia g, y = viés da sombra, z = 1/tamanho do mapa, w = passos
    vec4 height;          // x = Y da base; y = inverso da escala vertical (0 = uniforme); z = câmera paralela
    // Relatório #20: até 4 luzes de ponto/spot espalhadas na neblina (sem sombra).
    vec4 localPos[4];     // xyz posição no mundo; w = alcance (0 = sem janela)
    vec4 localColor[4];   // rgb cor × intensidade (mesma escala do PBR, queda 1/d² em px)
    vec4 localInfo;       // x = quantas; y = força dos raios
} p;

const float PI = 3.14159265359;

float phase_hg(float cosTheta, float g) {
    float g2 = g * g;
    return (1.0 - g2) / (4.0 * PI * pow(max(1.0 + g2 - 2.0 * g * cosTheta, 1e-4), 1.5));
}

float sun_visible(vec3 x) {
    if (p.sun.w < 0.5) return 1.0;
    vec4 s = p.shadowMatrix * vec4(x, 1.0);
    vec3 uvz = s.xyz / s.w;
    if (any(lessThan(uvz.xy, vec2(0.0))) || any(greaterThan(uvz.xy, vec2(1.0))) || uvz.z >= 1.0) return 1.0;
    float occ = textureLod(t_shadow, uvz.xy, 0.0).r;
    return uvz.z <= occ + p.cfg.y ? 1.0 : 0.0;
}

// Comprimento equivalente na densidade da base. A parte acima dela integra
// exp(-h) analiticamente. A parte abaixo fica na densidade máxima para evitar
// crescimento exponencial sob a base. As alturas são medidas em unidades da escala.
float fog_length(float L, float startY, float endY) {
    float a = (p.height.x - startY) * p.height.y;
    float b = (p.height.x - endY) * p.height.y;
    float lo = min(a, b);
    float hi = max(a, b);
    if (hi <= 0.0) return L;
    float above = lo >= 0.0 ? 1.0 : hi / (hi - lo);
    float bottom = max(lo, 0.0);
    float delta = hi - bottom;
    // Limite em raios quase horizontais, sem a subtração de valores perto de 1.
    float avg = delta < 0.001 ? exp(-0.5 * delta) : (1.0 - exp(-delta)) / delta;
    return L * mix(1.0, exp(-bottom) * avg, above);
}

void main() {
    float d = textureLod(t_depth, v_uv, 0.0).r;
    // Céu (profundidade 0): marcha até a distância máxima na mesma direção.
    vec4 w = p.worldFromClip * vec4(v_uv * 2.0 - 1.0, max(d, 1e-6), 1.0);
    vec3 P = w.xyz / w.w;
    vec3 C = p.camera.xyz;
    bool heightFog = p.height.y > 0.0;
    if (heightFog && p.height.z > 0.5) {
        // Na câmera paralela cada raio começa em sua posição no plano próximo.
        vec4 nearPoint = p.worldFromClip * vec4(v_uv * 2.0 - 1.0, 1.0, 1.0);
        C = nearPoint.xyz / nearPoint.w;
    }
    vec3 ray = P - C;
    float dist = length(ray);
    vec3 dir = ray / max(dist, 1e-6);
    float L = d <= 0.0 ? p.camera.w : min(dist, p.camera.w);

    float density = p.fog.w;
    float ph = phase_hg(dot(dir, p.sun.xyz), p.cfg.x);
    vec3 sunLight = p.sunColor.rgb * ph * 4.0 * PI * p.sunColor.w;   // 4π: a fase integra a 1
    vec3 ambient = p.fog.rgb;
    const int nLocal = clamp(int(p.localInfo.x + 0.5), 0, 4);
    // Se a luz não varia ao longo do segmento, a integral não precisa de amostras de sombra.
    if (heightFog && nLocal == 0 && (p.sunColor.w <= 0.0 || p.sun.w < 0.5)) {
        float T = exp(-density * fog_length(L, C.y, C.y + dir.y * L));
        o_vol = vec4((ambient + sunLight) * (1.0 - T), T);
        return;
    }

    int steps = int(p.cfg.w + 0.5);
    float dt = L / float(steps);
    float noise = fract(52.9829189 * fract(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715))));
    float T = 1.0;
    vec3 inscatter = vec3(0.0);
    float stepT = exp(-density * dt);
    for (int i = 0; i < steps; ++i) {
        float start = float(i) * dt;
        float t = start + noise * dt;
        vec3 x = C + dir * t;
        vec3 lum = ambient + sunLight * sun_visible(x);
        for (int j = 0; j < 4; ++j) {
            if (j >= nLocal) break;
            vec3 Lv = p.localPos[j].xyz - x;
            float d2 = max(dot(Lv, Lv), 1.0);
            float win = 1.0;
            if (p.localPos[j].w > 0.0) {
                float q = d2 / (p.localPos[j].w * p.localPos[j].w);
                win = clamp(1.0 - q * q, 0.0, 1.0); win *= win;
            }
            // Núcleo de 64 px: perto da lâmpada o brilho satura em vez de explodir.
            lum += p.localColor[j].rgb * phase_hg(dot(dir, Lv * inversesqrt(d2)), p.cfg.x) * 4.0 * PI
                 * p.localInfo.y * win / max(d2, 4096.0);
        }
        float transmittance = stepT;
        if (heightFog) {
            float startY = C.y + dir.y * start;
            transmittance = exp(-density * fog_length(dt, startY, startY + dir.y * dt));
        }
        // Espalhamento integrado no passo (Hillaire 2015): estável com passo grande.
        inscatter += T * lum * (1.0 - transmittance);
        T *= transmittance;
    }
    o_vol = vec4(inscatter, T);
}
