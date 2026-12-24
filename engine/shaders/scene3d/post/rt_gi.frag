#version 450
// =============================================================================
//  Aurea / shaders / scene3d / post / rt_gi.frag
//
//  A LUZ QUE REBATE em meia resolução (traçado de raios 2). Três passes com o
//  mesmo shader, pelo modo em rtLight.w:
//   0. junta: a posição e a normal saem da profundidade do pré-passe e poucos
//      raios por pixel, girados por um ruído de 4×4, procuram superfícies na
//      sonda. rgb = o que acharam, a = a parte que escapou para o céu.
//   1. desfoque horizontal que respeita a profundidade (soma os 4×4 vizinhos);
//   2. o vertical, já no formato que o PBR lê: em cima a luz, embaixo a
//      profundidade de cada texel (a reconstrução compara com a do pixel).
//  O bloco é o da cena com a inversa da câmera em `shadowMatrix`.
// =============================================================================
#define AUREA_ADV 1
#include "../common/scene.glsl"

layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 o_color;

layout(set = 0, binding = AUREA_TEX0) uniform sampler2D t_depth;
layout(set = 0, binding = AUREA_TEX1) uniform sampler2D t_light;
layout(set = 0, binding = AUREA_TEX2) uniform sampler2D t_probe;

void local_face(int face, out vec3 F, out vec3 R, out vec3 U) {
    if (face == 0)      { F = vec3( 1, 0, 0); R = vec3(0, 0, -1); U = vec3(0, 1, 0); }
    else if (face == 1) { F = vec3(-1, 0, 0); R = vec3(0, 0,  1); U = vec3(0, 1, 0); }
    else if (face == 2) { F = vec3(0,  1, 0); R = vec3(1, 0, 0); U = vec3(0, 0, -1); }
    else if (face == 3) { F = vec3(0, -1, 0); R = vec3(1, 0, 0); U = vec3(0, 0,  1); }
    else if (face == 4) { F = vec3(0, 0,  1); R = vec3( 1, 0, 0); U = vec3(0, 1, 0); }
    else                { F = vec3(0, 0, -1); R = vec3(-1, 0, 0); U = vec3(0, 1, 0); }
}
#include "../pbr/rt_trace.glsl"

float depth_at(ivec2 p) {
    return texelFetch(t_depth, clamp(p, ivec2(0), textureSize(t_depth, 0) - 1), 0).r;
}

vec3 world_at(ivec2 p, float z) {
    vec2 uv = (vec2(p) + 0.5) / vec2(textureSize(t_depth, 0));
    vec4 w = u.shadowMatrix * vec4(uv * 2.0 - 1.0, z, 1.0);
    return w.xyz / w.w;
}

// CONTATO: perto do ponto a sonda não distingue o que encosta (o raio dela nasce
// longe da superfície). Um trecho curto do raio é conferido na profundidade da
// tela; o que ele acha está à vista da câmera, onde a sonda também está, e a cor
// vem dela. O ponto achado tem de subir acima do plano da superfície.
bool contact(vec3 P, vec3 N, vec3 d, float reach, float jitter, out vec3 found) {
    found = vec3(0.0);
    ivec2 size = textureSize(t_depth, 0);
    float eye = length(P - u.cameraPos.xyz);
    for (int k = 0; k < 4; ++k) {
        float s = (float(k) + jitter) * 0.25;
        vec3 q = P + d * (reach * s);
        vec4 c = u.viewProj * vec4(q, 1.0);
        if (c.w <= 0.0) return false;
        vec2 uv = c.xy / c.w * 0.5 + 0.5;
        if (any(lessThan(uv, vec2(0.0))) || any(greaterThanEqual(uv, vec2(1.0)))) return false;
        ivec2 at = ivec2(uv * vec2(size));
        float z = depth_at(at);
        if (z <= 0.0) continue;
        vec3 w = world_at(at, z);
        float behind = length(q - u.cameraPos.xyz) - length(w - u.cameraPos.xyz);
        vec3 rise = w - P;
        if (behind > 0.0005 * eye && behind < reach && dot(rise, N) > 0.15 * length(rise)) {
            found = rt_radiance(w - u.rtProbe.xyz, 1.0);
            return true;
        }
    }
    return false;
}

vec4 gather(ivec2 p, float z) {
    vec3 P = world_at(p, z);
    // Dos dois vizinhos de cada eixo vale o da mesma superfície.
    float l = depth_at(p - ivec2(1, 0)), r = depth_at(p + ivec2(1, 0));
    float t = depth_at(p - ivec2(0, 1)), b = depth_at(p + ivec2(0, 1));
    vec3 dx = abs(l - z) < abs(r - z) ? P - world_at(p - ivec2(1, 0), l) : world_at(p + ivec2(1, 0), r) - P;
    vec3 dy = abs(t - z) < abs(b - z) ? P - world_at(p - ivec2(0, 1), t) : world_at(p + ivec2(0, 1), b) - P;
    vec3 N = cross(dy, dx);
    N = dot(N, N) > 1e-20 ? normalize(N) : normalize(u.cameraPos.xyz - P);
    vec3 toProbe = u.rtProbe.xyz - P;
    if (dot(N, u.cameraPos.xyz - P) < 0.0) N = -N;
    float probeDist = length(toProbe);
    float facing = clamp(abs(dot(N, toProbe)) / max(probeDist, 1e-4), 0.05, 1.0);
    vec3 origin = P + N * min(0.002 * length(u.rtBoxMax.xyz - u.rtBoxMin.xyz), 0.003 * probeDist / facing);

    int dirs = int(u.rtParams.z + 0.5), steps = int(u.rtParams.w + 0.5);
    float top = max(u.rtBoxMin.w - 1.0, 0.0);
    // Direções com peso do cosseno (Malley), giradas em cada pixel do bloco 4×4.
    int cell = (p.x & 3) + 4 * (p.y & 3);
    float turn = float((cell * 7 + (cell >> 2) * 3) & 15) / 16.0;
    vec3 T = normalize(abs(N.y) < 0.9 ? cross(N, vec3(0.0, 1.0, 0.0)) : cross(N, vec3(1.0, 0.0, 0.0)));
    vec3 B = cross(N, T);
    vec4 sum = vec4(0.0);
    for (int i = 0; i < 8; ++i) {
        if (i >= dirs) break;
        float r2 = (float(i) + fract(turn * 5.0 + 0.5 / 16.0)) / float(dirs);
        float a = 6.2831853 * (float(i) * 0.61803399 + turn);
        float rad = sqrt(r2);
        vec3 d = normalize(rad * (cos(a) * T + sin(a) * B) + sqrt(max(1.0 - r2, 0.02)) * N);
        bool hit = true;
        vec3 c;
        if (!contact(P, N, d, 0.06 * probeDist, 0.25 + 0.75 * fract(turn + float(i) * 0.37), c)) c = rt_trace_hit(origin, d, steps, min(1.0, top), min(3.0, top), 1, hit);
        // Um texel muito claro não pode virar pinta.
        c *= min(1.0, 12.0 / max(max(c.r, max(c.g, c.b)), 1e-3));
        sum += hit ? vec4(c, 0.0) : vec4(0.0, 0.0, 0.0, 1.0);
    }
    return sum / float(max(dirs, 1));
}

vec4 blur(ivec2 p, float z, ivec2 axis) {
    // A inclinação da superfície muda a profundidade de um texel para o outro:
    // a comparação desconta o plano do pixel.
    float before = depth_at(p - axis), after = depth_at(p + axis);
    float slope = abs(before - z) < abs(after - z) ? z - before : after - z;
    vec4 sum = vec4(0.0);
    float weight = 0.0;
    ivec2 last = textureSize(t_light, 0) - 1;
    for (int k = -4; k <= 4; ++k) {
        ivec2 q = clamp(p + axis * k, ivec2(0), last);
        float d = depth_at(q);
        if (d <= 0.0) continue;
        float off = abs(d - (z + slope * float(k))) / max(z, 1e-9);
        float w = exp(-0.09 * float(k * k) - off * 60.0);
        sum += w * texelFetch(t_light, q, 0);
        weight += w;
    }
    return sum / max(weight, 1e-5);
}

void main() {
    ivec2 size = textureSize(t_depth, 0);
    int mode = int(u.rtLight.w + 0.5);
    if (mode < 2) {
        ivec2 p = ivec2(gl_FragCoord.xy);
        float z = depth_at(p);
        o_color = z <= 0.0 ? vec4(0.0, 0.0, 0.0, 1.0) : mode == 0 ? gather(p, z) : blur(p, z, ivec2(1, 0));
        return;
    }
    ivec2 p = ivec2(gl_FragCoord.xy);
    if (p.y >= size.y) {
        o_color = vec4(depth_at(p - ivec2(0, size.y)), 0.0, 0.0, 1.0);
        return;
    }
    float z = depth_at(p);
    o_color = z <= 0.0 ? vec4(0.0, 0.0, 0.0, 1.0) : blur(p, z, ivec2(0, 1));
}
