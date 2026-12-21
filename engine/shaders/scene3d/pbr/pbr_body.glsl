// =============================================================================
//  Aurea / shaders / scene3d / pbr / pbr_body.glsl
//
//  Corpo do pbr.frag (o de sempre) e do pbr_rt.frag (1.2.0 F2, com AUREA_RT:
//  traçado de raios por software contra a sonda dinâmica da cena).
//
//  PBR metal-rugosidade do glTF: GGX (Trowbridge-Reitz) + Smith height-
//  correlated + Fresnel de Schlick, difusa de Lambert. Luzes pontuais
//  (direcional, ponto, spot com queda do KHR_lights_punctual) e o ambiente.
//
//  Ambiente: com IBL (irradiância + especular pré-filtrado + LUT da BRDF),
//  ou — enquanto não há mapa — um céu/chão analítico com a aproximação de
//  BRDF de Karis. Nos dois casos um metal importado REFLETE alguma coisa: não
//  aparece preto só porque a cena não tem luz.
//
//  Texturas: base e emissiva chegam em sRGB e a GPU lineariza (formato
//  _SRGB); metal/rugosidade, normal e oclusão são dados lineares.
// =============================================================================
#include "../common/scene.glsl"
#include "../common/hdr.glsl"

layout(location = 0) in vec3 v_world;
layout(location = 1) in vec3 v_normal;
layout(location = 2) in vec4 v_tangent;
layout(location = 3) in vec2 v_uv0;
layout(location = 4) in vec2 v_uv1;
layout(location = 5) in vec4 v_color;
layout(location = 6) in vec3 v_finishPosition;

// MRT do passe 3D (ver common/hdr.glsl): 0 = 2D de exibição — aqui só o
// alfa, que tapa planos/partículas atrás; 1 = a cena, linear HDR sem teto.
layout(location = 0) out vec4 o_color;
layout(location = 1) out vec4 o_scene;

layout(set = 0, binding = TEX_BASE) uniform sampler2D t_base;
layout(set = 0, binding = TEX_MR) uniform sampler2D t_mr;
layout(set = 0, binding = TEX_NORMAL) uniform sampler2D t_normal;
layout(set = 0, binding = TEX_OCCLUSION) uniform sampler2D t_occlusion;
layout(set = 0, binding = TEX_EMISSIVE) uniform sampler2D t_emissive;
#ifdef AUREA_RT
// 1.2.0 F2: a sonda dinâmica (atlas 2D com níveis) e a profundidade crua do
// atlas das luzes locais (busca de bloqueadores do PCSS) nos slots do IBL.
layout(set = 0, binding = TEX_IRRADIANCE) uniform sampler2D t_localDepth;
layout(set = 0, binding = TEX_PREFILTER) uniform sampler2D t_probe;
#else
layout(set = 0, binding = TEX_IRRADIANCE) uniform samplerCube t_irradiance;
layout(set = 0, binding = TEX_PREFILTER) uniform samplerCube t_prefilter;
#endif
layout(set = 0, binding = TEX_BRDF) uniform sampler2D t_brdf;
layout(set = 0, binding = TEX_SHADOW) uniform sampler2DShadow t_shadow;
layout(set = 0, binding = TEX_SHADOW_DEPTH) uniform sampler2D t_shadowDepth;
layout(set = 0, binding = TEX_SSAO) uniform sampler2D t_ssao;
layout(set = 0, binding = TEX_LOCAL_SHADOW) uniform sampler2DShadow t_localShadow;

// 0.4.6: sombra das luzes locais (atlas). A face é escolhida e projetada aqui
// com a MESMA convenção do C++ (SceneRenderer: local_face_basis) — sem matriz.
void local_face(int face, out vec3 F, out vec3 R, out vec3 U) {
    if (face == 0)      { F = vec3( 1, 0, 0); R = vec3(0, 0, -1); U = vec3(0, 1, 0); }
    else if (face == 1) { F = vec3(-1, 0, 0); R = vec3(0, 0,  1); U = vec3(0, 1, 0); }
    else if (face == 2) { F = vec3(0,  1, 0); R = vec3(1, 0, 0); U = vec3(0, 0, -1); }
    else if (face == 3) { F = vec3(0, -1, 0); R = vec3(1, 0, 0); U = vec3(0, 0,  1); }
    else if (face == 4) { F = vec3(0, 0,  1); R = vec3( 1, 0, 0); U = vec3(0, 1, 0); }
    else                { F = vec3(0, 0, -1); R = vec3(-1, 0, 0); U = vec3(0, 1, 0); }
}

#ifdef AUREA_RT
// 1.2.0 F2: até 4 luzes locais com sombra (a 3ª e a 4ª no fim do bloco).
vec4 ls_info(int s) { return s < 2 ? u.localShadow[s] : u.rtLocalShadow[s - 2]; }
vec4 ls_pos(int s) { return s < 2 ? u.localShadowPos[s] : u.rtLocalShadowPos[s - 2]; }
vec4 ls_dir(int s) { return s < 2 ? u.localShadowDir[s] : u.rtLocalShadowDir[s - 2]; }
// Disco de Vogel: k-ésima amostra de n, raio até 1.
vec2 rt_vogel(int k, int n) {
    float r = sqrt((float(k) + 0.5) / float(max(n, 1)));
    float a = float(k) * 2.39996323;
    return r * vec2(cos(a), sin(a));
}
#else
vec4 ls_info(int s) { return u.localShadow[s]; }
vec4 ls_pos(int s) { return u.localShadowPos[s]; }
vec4 ls_dir(int s) { return u.localShadowDir[s]; }
#endif

float local_shadow(int s, vec3 wpos, vec3 Ng) {
    if (u.localAtlas.w < 0.5) return 1.0;
    vec4 info = ls_info(s);
    vec4 lp = ls_pos(s);
    vec3 d0 = wpos - lp.xyz;
    vec3 F, R, U;
    int tile = int(info.x + 0.5);
    float tanH = 1.0;
    if (info.y > 0.5) {
        F = normalize(ls_dir(s).xyz);
        vec3 upRef = abs(F.y) > 0.95 ? vec3(1, 0, 0) : vec3(0, -1, 0);
        R = normalize(cross(upRef, F));
        U = cross(F, R);
        tanH = lp.w;
    } else {
        vec3 a = abs(d0);
        int face = a.x >= a.y && a.x >= a.z ? (d0.x >= 0.0 ? 0 : 1)
                 : a.y >= a.z ? (d0.y >= 0.0 ? 2 : 3) : (d0.z >= 0.0 ? 4 : 5);
        local_face(face, F, R, U);
        tile += face;
    }
    float z0 = dot(d0, F);
    if (z0 <= info.z) return 1.0;
    // Normal offset de ~1,5 texel na distância do ponto (sem acne nas faces).
    vec3 d = d0 + Ng * (z0 * tanH * 2.0 * u.localAtlas.z * 1.5);
    float z = dot(d, F);
    vec2 ndc = vec2(dot(d, R), dot(d, U)) / (z * tanH);
    if (abs(ndc.x) > 1.0 || abs(ndc.y) > 1.0) return 1.0;
    float depth = info.w * (z - info.z) / (z * (info.w - info.z)) - ls_dir(s).w;
    float half_ = 0.5 * u.localAtlas.z;
    vec2 cols = u.localAtlas.xy;
    vec2 cell = vec2(float(tile % int(cols.x + 0.5)), float(tile / int(cols.x + 0.5)));
#ifdef AUREA_RT
    // 1.2.0 F2: PCSS também nas luzes locais — a penumbra nasce estreita no
    // contato e abre com a distância bloqueador -> receptor (luz com raio
    // rtParams2.z no mundo). Busca de bloqueadores na profundidade crua.
    int blockers = int(u.rtParams2.x + 0.5);
    if (blockers > 0) {
        vec2 tc = ndc * 0.5 + 0.5;
        float lightUV = u.rtParams2.z / (2.0 * z * tanH);
        float searchUV = clamp(lightUV, 2.0 * half_, 0.12);
        float sumZ = 0.0, found = 0.0;
        for (int k = 0; k < 16; ++k) {
            if (k >= blockers) break;
            vec2 t = clamp(tc + rt_vogel(k, blockers) * searchUV, vec2(half_), vec2(1.0 - half_));
            float bd = textureLod(t_localDepth, (cell + t) / cols, 0.0).r;
            if (bd < depth) {
                // Profundidade normalizada (Z comum) -> distância ao longo da face.
                sumZ += info.w * info.z / max(info.w - bd * (info.w - info.z), 1e-6);
                found += 1.0;
            }
        }
        if (found < 0.5) return 1.0;
        float zb = sumZ / found;
        float penumbra = clamp(u.rtParams2.z * max(z - zb, 0.0) / max(zb, 1e-3) / (2.0 * z * tanH), half_, 0.12);
        int taps = int(u.rtParams2.y + 0.5);
        float lit = 0.0;
        for (int k = 0; k < 32; ++k) {
            if (k >= taps) break;
            vec2 t = clamp(tc + rt_vogel(k, taps) * penumbra, vec2(half_), vec2(1.0 - half_));
            lit += texture(t_localShadow, vec3((cell + t) / cols, depth));
        }
        return lit / float(max(taps, 1));
    }
#endif
    float sum = 0.0;
    for (int k = 0; k < 4; ++k) {
        vec2 o = vec2(k == 0 || k == 2 ? -0.5 : 0.5, k < 2 ? -0.5 : 0.5) * u.localAtlas.z;
        vec2 t = clamp(ndc * 0.5 + 0.5 + o, vec2(half_), vec2(1.0 - half_));
        sum += texture(t_localShadow, vec3((cell + t) / cols, depth));
    }
    return sum * 0.25;
}

#include "../common/shadow.glsl"

// Sombra da luz principal: PCSS (common/shadow.glsl). 1 = iluminado, 0 = na sombra.
float shadow_factor(vec3 world, vec3 Ng, vec3 L) {
    return aurea_shadow(t_shadow, t_shadowDepth, u.shadowMatrix, u.shadowParams, u.shadowParams2,
                        world, Ng, L, gl_FragCoord.xy);
}

vec2 uv_for(int slot) {
    int set = slot < 4 ? u.uvSet0[slot] : u.uvSet1.x;
    vec2 uv = set == 1 ? v_uv1 : v_uv0;
    vec4 x = u.uvXform[slot];
    float r = slot < 4 ? u.uvRot0[slot] : u.uvRot1.x;
    // KHR_texture_transform: escala, rotação, deslocamento (nessa ordem).
    uv *= x.zw;
    if (r != 0.0) {
        float c = cos(r), s = sin(r);
        uv = vec2(c * uv.x + s * uv.y, -s * uv.x + c * uv.y);
    }
    return uv + x.xy;
}

bool has_tex(int slot) { return (slot < 4 ? u.texMask0[slot] : u.texMask1.x) != 0; }

float D_GGX(float NdotH, float a2) {
    float cosine2 = NdotH * NdotH;
    float d = (1.0 - cosine2) + cosine2 * a2;
    return a2 / (PI * d * d);
}

float smith_projection(float cosAngle, float a2) {
    return sqrt(mix(a2, 1.0, cosAngle * cosAngle));
}

// Elliptical GGX with Smith masking on the same two roughness axes.
float specular_anisotropic(vec3 H, vec3 L, vec3 T, vec3 B, float NdotH, float NdotL,
                          float NdotV, vec2 alpha, vec2 invAlpha, float view) {
    vec3 h = vec3(vec2(dot(T, H), dot(B, H)) * invAlpha, NdotH);
    float d = max(dot(h, h), 1e-8);
    float distribution = (invAlpha.x * invAlpha.y) / (PI * d * d);
    float light = length(vec3(alpha * vec2(dot(T, L), dot(B, L)), NdotL));
    return distribution * 0.5 / max(NdotL * view + NdotV * light, 1e-5);
}

// Use the mesh's UVs when present. Project a pair of rest-space axes on
// unwrapped meshes so that the grains stay attached during motion and skinning.
void finish_frame(vec3 N, vec3 meshTangent, out vec3 T, out vec3 B, out vec2 uv, out mat2 uvGradient) {
    vec3 dx = dFdx(v_world), dy = dFdy(v_world);
    vec3 px = dFdx(v_finishPosition), py = dFdy(v_finishPosition);
    vec2 ux = dFdx(v_uv0), uy = dFdy(v_uv0);
    float det = ux.x * uy.y - ux.y * uy.x;
    uv = v_uv0;
    bool hasUV = abs(det) > max(1e-14, 0.001 * length(ux) * length(uy));
    if (!hasUV) {
        vec3 axis = abs(cross(px, py));
        if (axis.x > max(axis.y, axis.z)) {
            uv = v_finishPosition.yz;
            ux = px.yz;
            uy = py.yz;
        } else if (axis.y > axis.z) {
            uv = v_finishPosition.xz;
            ux = px.xz;
            uy = py.xz;
        } else {
            uv = v_finishPosition.xy;
            ux = px.xy;
            uy = py.xy;
        }
        det = ux.x * uy.y - ux.y * uy.x;
    }
    uvGradient = mat2(ux, uy);
    float uvSign = det < 0.0 ? -1.0 : 1.0;
    vec3 along = (dx * uy.y - dy * ux.y) * uvSign;
    vec3 across = (dy * ux.x - dx * uy.x) * uvSign;
    if (hasUV && has_tex(2) && u.uvSet0.z == 0 && dot(meshTangent, meshTangent) > 1e-12) {
        // Keep authored/smoothed tangents for glTF normal-mapped UV0 surfaces.
        along = meshTangent * (dot(meshTangent, along) < 0.0 ? -1.0 : 1.0);
    }
    T = along - dot(along, N) * N;
    if (dot(T, T) < 1e-18) {
        vec3 axis = abs(N.x) < 0.85 ? vec3(1.0, 0.0, 0.0) : vec3(0.0, 1.0, 0.0);
        T = axis - dot(axis, N) * N;
    }
    T = normalize(T);
    B = cross(N, T);
    B *= dot(B, across) < 0.0 ? -1.0 : 1.0;
}

float finish_hash(vec2 p) {
    vec3 h = fract(p.xyx * vec3(0.1031, 0.11369, 0.13787));
    h += dot(h, h.yzx + 19.19);
    return fract((h.x + h.y) * h.z);
}

// Value and signed slopes from one interpolated noise sample. Fade to the
// average when a cell approaches a pixel to avoid shimmering during playback.
vec3 finish_noise(vec2 p, mat2 gradient, vec2 frequency) {
    vec2 footprint = max(abs(gradient[0]), abs(gradient[1])) * frequency;
    float fade = 1.0 - smoothstep(0.3, 0.9, max(footprint.x, footprint.y));
    if (fade <= 0.0) return vec3(0.0);
    vec2 cell = floor(p);
    vec2 f = fract(p);
    vec2 blend = f * f * (3.0 - 2.0 * f);
    vec2 slope = 6.0 * f * (1.0 - f);
    float ab = finish_hash(cell);
    float c = finish_hash(cell + vec2(0.0, 1.0)) - ab;
    float b = finish_hash(cell + vec2(1.0, 0.0)) - ab;
    float d = finish_hash(cell + vec2(1.0, 1.0)) - ab - b - c;
    return vec3(ab + dot(blend, vec2(b, c)) + d * blend.x * blend.y - 0.5,
                slope * (vec2(b, c) + d * blend.yx)) * fade;
}

float fresnel_weight(float cosAngle) {
    float x = 1.0 - cosAngle;
    float x2 = x * x;
    return x2 * x2 * x;
}

// Visibilidade de Kelemen para o verniz (camada fina e lisa, barata).
float V_Kelemen(float LdotH) {
    return 0.25 / max(LdotH * LdotH, 1e-4);
}

// AA especular geométrico (Tokuyoshi & Kaplanyan): onde a normal muda rápido
// dentro do pixel, a rugosidade sobe o bastante para o brilho não virar
// cintilação/serrilhado (quinas, curvas finas, malha densa ao longe).
float normal_filter_kernel(vec3 n) {
    vec3 du = dFdx(n), dv = dFdy(n);
    return min(0.5 * (dot(du, du) + dot(dv, dv)), 0.18);
}

float filtered_alpha_squared(float roughness, float kernel) {
    float alpha = roughness * roughness;
    return clamp(alpha * alpha + kernel, 0.000004100625, 1.0); // (0.045 ^ 4)
}

// Oclusão especular (Lagarde): o AO da textura escurece o reflexo só onde a
// cavidade o bloquearia, sem apagar o brilho de superfícies abertas.
float specular_occlusion(float NdotV, float ao, float roughness) {
    if (ao >= 1.0) return 1.0;
    return clamp(pow(NdotV + ao, exp2(-16.0 * roughness - 1.0)) - 1.0 + ao, 0.0, 1.0);
}

// Karis, "Physically Based Shading on Mobile" — ajuste analítico da LUT.
vec2 env_brdf_approx(float NdotV, float roughness) {
    const vec4 c0 = vec4(-1.0, -0.0275, -0.572, 0.022);
    const vec4 c1 = vec4(1.0, 0.0425, 1.04, -0.04);
    vec4 r = roughness * c0 + c1;
    float a004 = min(r.x * r.x, exp2(-9.28 * NdotV)) * r.x + r.y;
    return vec2(-1.04, 1.04) * a004 + r.zw;
}

// Ambiente analítico: gradiente céu → horizonte → chão. "Para cima" = −Y.
vec3 analytic_env(vec3 dir, float blur) {
    float up = -dir.y;
    vec3 horizon = mix(u.groundColor.rgb, u.skyColor.rgb, 0.5);
    float k = mix(0.25, 1.0, blur);
    vec3 c = up >= 0.0 ? mix(horizon, u.skyColor.rgb, pow(clamp(up, 0.0, 1.0), k))
                       : mix(horizon, u.groundColor.rgb, pow(clamp(-up, 0.0, 1.0), k));
    return c;
}

vec3 rotate_env(vec3 d) {
    // Altura da luz do objeto (groundColor.w, rad): inclina o mapa em torno do
    // eixo X da câmera ANTES do giro — a luz principal sobe/desce e os reflexos
    // andam junto. 0 em todo ambiente que não é o próprio de um objeto.
    float t = u.groundColor.w;
    if (t != 0.0) {
        float ct = cos(t), st = sin(t);
        d = vec3(d.x, ct * d.y - st * d.z, st * d.y + ct * d.z);
    }
    float r = u.envParams.w;
    if (r == 0.0) return d;
    float c = cos(r), s = sin(r);
    return vec3(c * d.x + s * d.z, d.y, -s * d.x + c * d.z);
}

// O cubemap do ambiente é "Y para cima" (convenção de HDRI); o mundo do Aurea é
// Y para baixo. Converte a direção antes de amostrar.
vec3 env_dir(vec3 worldDir) { return rotate_env(vec3(worldDir.x, -worldDir.y, -worldDir.z)); }

// Mapeamento rugosidade → mip do especular pré-filtrado (dono: construção do IBL).
// Rugosidade perceptual → LOD (Frostbite/Unity): lod = (mips−1)·r·(1,7−0,7r).
// Os mips são gerados com a inversa (Environment.cpp, specular_lod).
#ifndef AUREA_RT
float env_lod(float roughness) { float r = clamp(roughness, 0.0, 1.0); return max(u.envParams.z - 1.0, 0.0) * r * (1.7 - 0.7 * r); }
vec3 sample_prefilter(vec3 worldDir, float roughness) {
    vec3 dir = env_dir(worldDir);
    vec3 dx = dFdx(dir), dy = dFdy(dir);
    // Diferencial de P / major(P), calculado na face central. A projeção mantém
    // a nitidez do material nos ângulos onde a antiga estimativa superabria o mip.
    vec3 axis = abs(dir);
    int faceAxis = axis.x >= max(axis.y, axis.z) ? 0 : axis.y >= axis.z ? 1 : 2;
    float invDominant = 1.0 / dir[faceAxis];
    vec3 projected = dir * invDominant;
    dx -= projected * dx[faceAxis];
    dy -= projected * dy[faceAxis];
    float texels = 0.5 * float(textureSize(t_prefilter, 0).x) * invDominant;
    float footprint2 = max(dot(dx, dx), dot(dy, dy)) * texels * texels;
    float lod = max(env_lod(roughness), 0.5 * log2(max(footprint2, 1.0)));
    return textureLod(t_prefilter, dir, lod).rgb;
}
#else
// =============================================================================
// 1.2.0 F2 - TRAÇADO DE RAIOS POR SOFTWARE contra a sonda dinâmica.
//
// A sonda (SceneRenderer, passes "3d-rt-*"): 6 faces de cubo com a convenção
// de local_face, num atlas 3x2 por nível; os níveis empilhados (o nível k
// começa em v = 1 - 2^-k, faces de F*2^-k px). rgb = radiância linear (antes
// da exposição do grupo), a = distância do texel ao centro (céu = 65000). O
// raio marcha no mundo e compara a distância do ponto ao centro com a
// guardada na direção dele: passou para trás de uma superfície = acerto.
// Aproximação: a sonda só vê o que é visível do centro dela.
// =============================================================================
int rt_face(vec3 d) {
    vec3 a = abs(d);
    return a.x >= a.y && a.x >= a.z ? (d.x >= 0.0 ? 0 : 1)
         : a.y >= a.z ? (d.y >= 0.0 ? 2 : 3) : (d.z >= 0.0 ? 4 : 5);
}

// uv no atlas: região com origem `origin`, faces de `cellSize` (uv) e `px` texels.
vec2 rt_atlas_uv(vec3 d, vec2 origin, vec2 cellSize, float px) {
    int face = rt_face(d);
    vec3 F, R, U;
    local_face(face, F, R, U);
    float z = max(dot(d, F), 1e-6);
    vec2 st = vec2(dot(d, R), dot(d, U)) / z * 0.5 + 0.5;
    st = clamp(st, vec2(0.5 / px), vec2(1.0 - 0.5 / px));
    return origin + (vec2(float(face % 3), float(face / 3)) + st) * cellSize;
}

vec4 rt_fetch(vec3 d, float level) {
    float scale = exp2(-level);
    return textureLod(t_probe, rt_atlas_uv(d, vec2(0.0, 1.0 - scale), vec2(1.0 / 3.0, 0.25) * scale,
                                           max(u.rtBoxMax.w * scale, 1.0)), 0.0);
}

// Radiância com desfoque contínuo (mistura dos dois níveis vizinhos).
vec3 rt_radiance(vec3 d, float lod) {
    float top = max(u.rtBoxMin.w - 1.0, 0.0);
    lod = clamp(lod, 0.0, top);
    float l0 = floor(lod);
    vec3 a = rt_fetch(d, l0).rgb;
    if (lod - l0 < 1e-3) return a;
    return mix(a, rt_fetch(d, min(l0 + 1.0, top)).rgb, lod - l0);
}

// Rugosidade → nível de desfoque da sonda (o mapeamento de sempre).
float rt_lod(float roughness) {
    float r = clamp(roughness, 0.0, 1.0);
    return max(u.rtBoxMin.w - 1.0, 0.0) * r * (1.7 - 0.7 * r);
}

// Irradiância do CÉU estático (a mesma E/pi do pbr.frag), região (0,5; 0,5).
vec3 rt_sky_irradiance(vec3 d) {
    return textureLod(t_probe, rt_atlas_uv(d, vec2(0.5), vec2(1.0 / 12.0, 1.0 / 16.0),
                                           max(u.rtBoxMax.w * 0.25, 1.0)), 0.0).rgb;
}

// Distância até a parede da caixa da cena, de P (dentro dela) na direção d.
float rt_exit(vec3 P, vec3 d) {
    vec3 safe = mix(d, vec3(1e-6), lessThan(abs(d), vec3(1e-6)));
    vec3 t1 = (u.rtBoxMin.xyz - P) / safe, t2 = (u.rtBoxMax.xyz - P) / safe;
    vec3 far_ = max(t1, t2);
    return min(min(far_.x, far_.y), far_.z);
}

// O RAIO: marcha de P ao longo de d (passos que crescem) contra a distância
// guardada no nível `depthLevel`; no acerto, bisseções e a cor do ponto no
// desfoque `lod`. Sem acerto até a parede: a cor da sonda nessa direção a
// partir do centro (projeção na caixa - o céu e o que está longe).
//
// 1.2.4 (item 7, "reflexo com linhas"): f = distância do ponto ao centro −
// distância guardada (< 0 na frente do que a sonda vê, > 0 atrás). A regra de
// sempre só aceita o ponto LOGO atrás (espessura de 1,5 passo ou 4%); numa
// superfície que a sonda vê de lado (chão rasante, face de cubo quase
// paralela) o primeiro ponto atrás passa da espessura numa linha da tela e não
// passa na vizinha: faixas alternadas de acerto e de céu. Agora, quando o raio
// CRUZA (f < 0 e depois f ≥ 0) sem salto grande na distância guardada, as
// bisseções acham o cruzamento: superfície contínua = o resto encolhe com as
// bisseções e vale como acerto; borda de objeto (o raio passa por trás) = o
// resto não encolhe e a marcha segue. `refine` limita essas tentativas
// (custo com teto: no máximo 4 leituras a mais por tentativa).
vec3 rt_trace_hit(vec3 P, vec3 d, int steps, float depthLevel, float lod, int refine, out bool hit) {
    hit = false;
    vec3 C = u.rtProbe.xyz;
    float tExit = rt_exit(P, d);
    if (!(tExit > 0.0)) return rt_radiance(d, lod);
    // 1.2.4: o começo e os passos medidos pela distância até a SONDA (o erro
    // dela cresce com a distância), não pela caixa da cena. A caixa inclui o
    // chão inteiro: num chão grande 1% dela passava de 50 px, o primeiro ponto
    // já caía DENTRO do objeto em pé no chão e os passos pulavam o objeto -
    // o reflexo sumia no contato e saía cortado pela metade.
    // O nível grosso (luz que rebate: nível 2, distância MÍNIMA dos vizinhos)
    // engorda os objetos e a linha do horizonte em texels: o começo fica fora
    // dessa margem (1,5 texel do nível visto do centro), com o teto de antes.
    float z0 = max(length(P - C), 1.0);
    float texelAngle = 1.5708 / max(u.rtBoxMax.w * exp2(-depthLevel), 1.0);
    float t0 = min(0.01 * length(u.rtBoxMax.xyz - u.rtBoxMin.xyz), max(0.004, 1.5 * texelAngle) * z0);
    if (tExit <= t0) return rt_radiance(P + d * tExit - C, lod);
    // Passo projetivo: a direção vista do centro varre a sonda por igual (perto
    // do centro, passos curtos; longe, longos), nunca mais largo que o
    // quadrático de antes.
    float proj = z0 / max(length(P + d * tExit - C), 1.0);
    vec3 v = P + d * t0 - C;
    float prevT = t0;
    float prevStored = rt_fetch(v, depthLevel).a;
    float prevF = length(v) - prevStored;
    float a = 0.0, b = -1.0;
    bool refined = false;
    int tries = 0;
    // O começo já logo atrás de uma superfície: o raio nasce encostado nela
    // (o chão junto ao pé do objeto) - acerto ali mesmo, sem a faixa escura
    // entre o objeto e o reflexo dele.
    // Só no nível nítido: no grosso a distância engordada daria acerto falso.
    if (depthLevel < 0.5 && prevF >= 0.0 && prevF < 0.04 * prevStored) { a = t0; b = t0; refined = true; }
    for (int i = 1; i <= 32; ++i) {
        if (i > steps || b >= 0.0) break;
        float s = float(i) / float(steps);
        float t = t0 + (tExit - t0) * min(s * s, proj * s / (1.0 - s + proj * s));
        v = P + d * t - C;
        float stored = rt_fetch(v, depthLevel).a;
        float f = length(v) - stored;
        if (f >= 0.0) {
            // Logo atrás de uma superfície vista da sonda = acerto (a regra de sempre).
            if (f < max(1.5 * (t - prevT), 0.04 * stored)) { a = prevT; b = t; break; }
            // Cruzou uma superfície vista de lado entre as duas amostras?
            if (prevF < 0.0 && tries < refine && prevStored < 2.0 * stored) {
                ++tries;
                float lo = prevT, hi = t, fHi = f;
                for (int k = 0; k < 4; ++k) {
                    float m = 0.5 * (lo + hi);
                    vec3 w = P + d * m - C;
                    float fm = length(w) - rt_fetch(w, depthLevel).a;
                    if (fm >= 0.0) { hi = m; fHi = fm; } else lo = m;
                }
                if (fHi < max(0.25 * (f - prevF), 0.04 * stored)) { a = lo; b = hi; refined = true; break; }
            }
            // Muito atrás = o raio passou por trás de outro objeto (ali a sonda não vê): segue.
        }
        prevT = t;
        prevStored = stored;
        prevF = f;
    }
    if (b < 0.0) return rt_radiance(P + d * tExit - C, lod);
    if (!refined) {
        for (int k = 0; k < 4; ++k) {
            float m = 0.5 * (a + b);
            vec3 w = P + d * m - C;
            if (length(w) >= rt_fetch(w, depthLevel).a) b = m; else a = m;
        }
    }
    hit = true;
    return rt_radiance(P + d * b - C, lod);
}

vec3 rt_trace(vec3 P, vec3 d, int steps, float depthLevel, float lod) {
    bool hit;
    return rt_trace_hit(P, d, steps, depthLevel, lod, 2, hit);
}

// A LUZ QUE REBATE (GI de 1 rebatimento): média com peso do cosseno de raios
// em volta da normal. O raio que acerta uma superfície traz a cor dela (nível
// mais desfocado da sonda); o que escapa para o céu vale a irradiância do céu
// estático (`sky`, a média certa do cosseno) — céu aberto = o mesmo de sem
// traçado, sem o ruído de poucas direções. Parede vermelha perto do chão =
// raios que acertam vermelho = chão avermelhado; teto/objeto em cima = oclusão.
vec3 rt_diffuse(vec3 P, vec3 N, vec3 sky) {
    int dirs = int(u.rtParams.z + 0.5);
    int steps = int(u.rtParams.w + 0.5);
    float top = max(u.rtBoxMin.w - 1.0, 0.0);
    float depthLevel = min(2.0, top);
    vec3 T = normalize(abs(N.y) < 0.9 ? cross(N, vec3(0.0, 1.0, 0.0)) : cross(N, vec3(1.0, 0.0, 0.0)));
    vec3 B = cross(N, T);
    bool hit;
    vec3 c = rt_trace_hit(P, N, steps, depthLevel, top, 1, hit);
    vec3 sum = hit ? c : sky;
    float weight = 1.0;
    for (int i = 0; i < 8; ++i) {
        if (i >= dirs - 1) break;
        float angle = 6.2831853 * float(i) / float(max(dirs - 1, 1));
        vec3 d = normalize(N + 0.9 * (cos(angle) * T + sin(angle) * B));
        float w = dot(d, N);
        c = rt_trace_hit(P, d, steps, depthLevel, top, 1, hit);
        sum += (hit ? c : sky) * w;
        weight += w;
    }
    return sum / weight;
}

// EMISSIVOS como luzes de área esféricas (sem sombra): a irradiância de uma
// esfera de raio r e radiância L a uma distância d é E/pi = L (r/d)^2 cos. A
// superfície do próprio emissivo (dentro do raio) não recebe a si mesma.
vec3 rt_emitters(vec3 P, vec3 N) {
    vec3 sum = vec3(0.0);
    int count = int(u.rtParams3.x + 0.5);
    for (int i = 0; i < 4; ++i) {
        if (i >= count) break;
        vec3 d = u.rtEmitPos[i].xyz - P;
        float r = max(u.rtEmitPos[i].w, 1e-3);
        float d2 = dot(d, d);
        float dist = sqrt(d2);
        float outside = clamp((dist - r) / r, 0.0, 1.0);
        float cosT = clamp(dot(N, d / max(dist, 1e-4)), 0.0, 1.0);
        sum += u.rtEmitColor[i].rgb * (r * r / (d2 + r * r)) * cosT * outside;
    }
    return sum;
}
#endif

// Tone mapping "PBR Neutral" (Khronos): leva a cena (linear, sem teto) para o
// espaço de trabalho do compositor (linear, 0..1) preservando a cor base até
// ~0,76 e comprimindo só os realces. É a transformação de SAÍDA do grupo 3D —
// aplicada uma vez, aqui; o 2D nunca passa por ela.
vec3 pbr_neutral(vec3 color) {
    const float startCompression = 0.8 - 0.04;
    const float desaturation = 0.15;
    float x = min(color.r, min(color.g, color.b));
    float offset = x < 0.08 ? x - 6.25 * x * x : 0.04;
    color -= offset;
    float peak = max(color.r, max(color.g, color.b));
    if (peak < startCompression) return color;
    const float d = 1.0 - startCompression;
    float newPeak = 1.0 - d * d / (peak + d - startCompression);
    color *= newPeak / peak;
    float g = 1.0 - 1.0 / (desaturation * (peak - newPeak) + 1.0);
    return mix(color, vec3(newPeak), g);
}

void main() {
    // --- Cor base e alfa -------------------------------------------------------
    vec4 base = u.baseColor * v_color;
    int finish = int(u.metalFinish.w + 0.5) - 1;
    int mode = int(u.alpha.y + 0.5);
    bool useBaseRGB = finish < 0 || (u.texMask1.y & 1) != 0;
    if (finish >= 0) base.rgb = u.baseColor.rgb;
    if (has_tex(0) && (useBaseRGB || mode != 0)) {
        vec4 texel = texture(t_base, uv_for(0));
        if (useBaseRGB) base.rgb *= texel.rgb;
        base.a *= texel.a;
    }
    // Modo 3 = MASK com MSAA: recorte por COBERTURA (alpha-to-coverage +
    // alpha-to-one no pipeline). O alfa vira uma rampa de ~1 pixel em volta do
    // corte (derivada de tela) e as amostras do pixel fazem o degradê — folha,
    // grade e cabelo sem escada. Sem MSAA (modo 1), o descarte de sempre.
    float coverage = 1.0;
    if (mode == 3) {
        coverage = clamp((base.a - u.alpha.x) / max(fwidth(base.a), 1e-4) + 0.5, 0.0, 1.0);
        if (coverage <= 0.0) discard;
    } else if (mode == 1 && base.a < u.alpha.x) discard;
    float alpha = mode == 2 ? base.a : 1.0;

    // --- Recorte (0.3.1, SceneInstance::holdout) ----------------------------------
    // Objeto de outro grupo 3D: só a profundidade. A cor e o alfa saem 0, e o
    // que estiver atrás dele neste grupo some (o outro grupo desenha a frente).
    if (u.alpha.z > 1.5) {
        o_color = vec4(0.0);
        o_scene = vec4(0.0);
        return;
    }

    // --- 0.5.4 Cartoon (texto 3D, Material::toon) -----------------------------------
    // Cor de EXIBIÇÃO como o unlit (fora do tone map e do bloom): a cor
    // escolhida é a cor que aparece.
    //  z = −4: CONTORNO (casco + vincos, aberto no vértice) — tinta lisa.
    //  z = −1 − brilho: CEL — 2 faixas por uma luz-chave presa à câmera (de cima,
    //  um pouco da esquerda), sem especular; com brilho > 0 a faixa clara onde
    //  uv1.y (direção do chanfro no espaço do texto, Y para cima) aponta para cima.
    if (u.alpha.z < -6.5) {
        vec3 Ntoon = normalize(v_normal);
        if (u.alpha.w > 0.5 && !gl_FrontFacing) Ntoon = -Ntoon;
        vec3 view = normalize(u.cameraPos.xyz - v_world);
        vec3 key = view + vec3(-0.4, -0.85, 0.0);
        if (u.lightCount.x > 0.5) {
            key = u.lightPos[0].xyz - v_world * step(0.5, u.lightPos[0].w);
        }
        float light = clamp(dot(Ntoon, key * inversesqrt(max(dot(key, key), 1e-6))), 0.0, 1.0);
        float bands = clamp(-u.alpha.z - 5.0, 2.0, 6.0);
        float width = clamp(fwidth(light) * bands, 1e-4, 0.35);
        float level = light * bands;
        float tone = (floor(max(0.0, level - width)) + smoothstep(1.0 - width, 1.0 + width, fract(level - width) + width))
                     / (bands - 1.0);
        vec3 color = base.rgb * mix(0.36, 1.0, clamp(tone, 0.0, 1.0)) * u.cameraPos.w;
        float coverageAlpha = mode == 3 ? coverage : alpha;
        o_color = vec4(color * alpha, coverageAlpha);
        o_scene = vec4(0.0, 0.0, 0.0, coverageAlpha);
        return;
    }
    if (u.alpha.z == -4.0) {
        vec3 ink = base.rgb * u.cameraPos.w;
        float toonA = mode == 3 ? coverage : alpha;
        o_color = vec4(ink * alpha, toonA);
        o_scene = vec4(0.0, 0.0, 0.0, toonA);
        return;
    }
    if (u.alpha.z < -0.5) {
        float highlight = clamp(-u.alpha.z - 1.0, 0.0, 1.0);
        vec3 Nt = normalize(v_normal);
        if (u.alpha.w > 0.5 && !gl_FrontFacing) Nt = -Nt;
        vec3 Vt = normalize(u.cameraPos.xyz - v_world);
        // Mundo do Aurea: Y para BAIXO ("para cima" = −Y).
        vec3 Lt = normalize(Vt + vec3(-0.35, -1.1, 0.0));
        float ndl = dot(Nt, Lt) - 0.05;
        float lit = clamp(ndl / max(fwidth(ndl), 1e-4) + 0.5, 0.0, 1.0);
        vec3 toon = base.rgb * mix(0.8, 1.0, lit);
        if (highlight > 0.0) {
            float upward = v_uv1.y - 0.35;
            float band = clamp(upward / max(fwidth(upward), 1e-4) + 0.5, 0.0, 1.0);
            toon = mix(toon, mix(toon, vec3(1.0), 0.7), band * highlight);
        }
        toon *= u.cameraPos.w;
        float toonA = mode == 3 ? coverage : alpha;
        o_color = vec4(toon * alpha, toonA);
        o_scene = vec4(0.0, 0.0, 0.0, toonA);
        return;
    }

    // --- Sem iluminação (KHR_materials_unlit) ------------------------------------
    if (u.alpha.z > 0.5) {
        // Unlit é cor de EXIBIÇÃO (texto, logotipo): vai no alvo 2D, fora do
        // tone map e do bloom — a cor escolhida é a cor que aparece.
        vec3 c = base.rgb * u.cameraPos.w;
        o_color = vec4(c * alpha, mode == 3 ? coverage : alpha);
        o_scene = vec4(0.0, 0.0, 0.0, mode == 3 ? coverage : alpha);
        return;
    }

    // --- Normal (mapa em espaço tangente, sinal da bitangente em w) ------------
    vec3 N = normalize(v_normal);
    vec3 T = v_tangent.xyz;
    bool twoSided = u.alpha.w > 0.5;
    bool back = twoSided && !gl_FrontFacing;
    if (back) {
        N = -N;
        T = -T;
    }
    // Normal geométrica: o verniz é liso por cima do relevo (pintura de carro).
    vec3 Ng = N;
    bool normalTexture = has_tex(2);
    if (normalTexture && dot(T, T) > 1e-12) {
        T = normalize(T - N * dot(N, T));
        // Face de trás: N, T E B invertem juntos (antes o verde do mapa invertia).
        vec3 B = cross(N, T) * (v_tangent.w < 0.0 ? -1.0 : 1.0) * (back ? -1.0 : 1.0);
        vec3 tn = texture(t_normal, uv_for(2)).xyz * 2.0 - 1.0;
        tn.xy *= u.mr.z;
        N = normalize(mat3(T, B, N) * tn);
    }
    // --- Metal / rugosidade --------------------------------------------------
    float metallic = u.mr.x;
    float roughness = u.mr.y;
    if (has_tex(1) && (finish < 0 || (u.texMask1.y & 2) != 0)) {
        vec4 mrs = texture(t_mr, uv_for(1));
        roughness *= mrs.g;
        metallic *= mrs.b;
    }
    vec3 finishT = vec3(0.0), finishB = vec3(0.0);
    float anisotropy = clamp(u.metalFinish.x, 0.0, 1.0);
    float amount = clamp(u.metalFinish.z, 0.0, 1.0);
    if (finish < 0) anisotropy = 0.0;
    bool finishPerturbed = finish > 0 && amount > 0.0;
    if (anisotropy > 0.0 || finishPerturbed) {
        vec2 uv;
        mat2 gradient;
        finish_frame(N, T, finishT, finishB, uv, gradient);
        float c = cos(u.metalFinish.y), s = sin(u.metalFinish.y);
        mat2 rotation = mat2(c, -s, s, c);
        uv = rotation * uv;
        gradient = rotation * gradient;
        vec3 tangent = c * finishT + s * finishB;
        finishB = -s * finishT + c * finishB;
        finishT = tangent;
        vec2 slope = vec2(0.0);
        if (finishPerturbed && finish == 1) {
            vec2 frequency = vec2(7.0, 150.0);
            vec3 grain = finish_noise(uv * frequency, gradient, frequency);
            roughness += amount * grain.x * 0.16;
            slope = grain.yz * vec2(0.008, 0.12);
        } else if (finishPerturbed && finish == 2) {
            vec2 frequency = vec2(18.0, 20.0);
            vec3 dents = finish_noise(uv * frequency, gradient, frequency);
            vec2 detailFrequency = vec2(61.0, 65.0);
            vec3 grain = finish_noise(uv * detailFrequency + vec2(19.2, 7.8), gradient, detailFrequency);
            roughness += amount * (dents.x * 0.18 + grain.x * 0.08);
            slope = dents.yz * (0.28 + dents.x * 0.16) + grain.yz * 0.055;
        } else if (finishPerturbed && finish == 3) {
            vec2 frequency = vec2(12.0, 15.0);
            vec3 patches = finish_noise(uv * frequency, gradient, frequency);
            vec2 detailFrequency = vec2(52.0, 61.0);
            vec3 pits = finish_noise(uv * detailFrequency + vec2(5.1, 14.3), gradient, detailFrequency);
            float oxide = amount * smoothstep(-0.14, 0.34, patches.x + pits.x * 0.35);
            roughness += oxide * 0.33;
            metallic *= 1.0 - oxide * 0.62;
            base.rgb *= 1.0 - oxide * 0.66;
            slope = pits.yz * (0.05 + oxide * 0.10);
        }
        if (finishPerturbed) N = normalize(N + amount * (slope.x * finishT + slope.y * finishB));
        if (anisotropy > 0.0) {
            float orientation = dot(cross(finishT, finishB), N) < 0.0 ? -1.0 : 1.0;
            finishT = normalize(finishT - dot(finishT, N) * N);
            finishB = cross(N, finishT) * orientation;
        }
    }
    vec3 V = normalize(u.cameraPos.xyz - v_world);
    float NdotV = clamp(dot(N, V), 1e-4, 1.0);
    roughness = clamp(roughness, 0.0, 1.0);
    metallic = clamp(metallic, 0.0, 1.0);
    // A luz direta filtra a distribuição GGX pela variação da normal.
    // O ambiente usa a rugosidade do material, pois sample_prefilter cobre
    // a variação do reflexo no pixel ao escolher o mip do cubemap.
    int count = int(u.lightCount.x + 0.5);
    bool hasLights = count > 0;
    float normalKernel = hasLights ? normal_filter_kernel(N) : 0.0;
    float a2 = filtered_alpha_squared(roughness, normalKernel);
    bool brushed = anisotropy > 0.0;
    float anisotropicAspect = brushed ? sqrt(1.0 - 0.85 * anisotropy) : 1.0;
    vec3 diffuseColor = base.rgb * (1.0 - metallic);
    // F0 do dielétrico pelo IOR (1,5 → 0,04 como antes) e KHR_materials_specular.
    float iorF0 = (u.clearcoat.z - 1.0) / (u.clearcoat.z + 1.0);
    float specStrength = u.clearcoat.w;
    vec3 dielectricF0 = min(vec3(iorF0 * iorF0) * u.specularColor.rgb, vec3(1.0)) * specStrength;
    vec3 f0 = clamp(mix(dielectricF0, base.rgb, metallic), 0.0, 1.0);
    float f90 = mix(specStrength, 1.0, metallic);
    // Verniz (KHR_materials_clearcoat).
    float cc = u.clearcoat.x;
    bool coated = cc > 0.0;
    float ccRough = clamp(u.clearcoat.y, 0.0, 1.0);
    float NcdotV = coated ? clamp(dot(Ng, V), 1e-4, 1.0) : 0.0;
    float ccFv = coated ? cc * (0.04 + 0.96 * fresnel_weight(NcdotV)) : 0.0;
    // Transmissão fina (vidro): o que passa pela superfície não é difuso.
    float transmission = u.specularColor.w;
    diffuseColor *= 1.0 - transmission;
    // Compensação de energia multi-espalhamento (Fdez-Agüera): metal rugoso
    // deixa de escurecer por perder a luz que quica entre as microfacetas.
    bool environmentEnabled = u.envParams.x > 0.0;
    bool ibl = environmentEnabled && u.envParams.y > 0.5;
    vec2 dfg = hasLights || ibl ? texture(t_brdf, vec2(NdotV, roughness)).rg : vec2(0.0);

    // --- Luzes pontuais ----------------------------------------------------------
    // Difuso e especular separados: na transparência só o difuso é coberto.
    vec3 colorD = vec3(0.0), colorS = vec3(0.0);
    // 0.4.6 FOLHAGEM: recorte por transparência + dupla face (folha, mato,
    // grama de cartão) deixa a luz ATRAVESSAR — o verso acende verde contra o
    // sol, como no "Translucent BSDF" do Blender. Mais forte olhando para a luz.
    bool foliage = (mode == 1 || mode == 3) && u.alpha.w > 0.5;
    // 0.5.1: R = oclusão de tela, G = sombra de contato do sol (branco = sem efeito).
    vec2 ssao = vec2(1.0);
    if (u.aoParams.x > 0.5) ssao = textureLod(t_ssao, gl_FragCoord.xy * u.aoParams.zw, 0.0).rg;
    int contactLight = int(u.aoParams.y + 0.5) - 1;
    if (hasLights) {
        float directEss = clamp(dfg.x + dfg.y, 1e-3, 1.0);
        vec3 energyComp = 1.0 + f0 * (1.0 / directEss - 1.0);
        vec3 lambert = diffuseColor / PI;
        float smithView;
        vec2 anisoAlpha = vec2(1.0), inverseAnisoAlpha = vec2(1.0);
        if (brushed) {
            anisoAlpha = clamp(sqrt(a2) * vec2(1.0 / anisotropicAspect, anisotropicAspect), 0.001, 1.0);
            inverseAnisoAlpha = 1.0 / anisoAlpha;
            smithView = length(vec3(anisoAlpha * vec2(dot(finishT, V), dot(finishB, V)), NdotV));
        } else {
            smithView = smith_projection(NdotV, a2);
        }
        float ccA2 = 0.0;
        if (coated) {
            float coatKernel = normalTexture || finishPerturbed ? normal_filter_kernel(Ng) : normalKernel;
            ccA2 = filtered_alpha_squared(ccRough, coatKernel);
        }
        float screenLight = mix(1.0, ssao.r, 0.25);
        for (int i = 0; i < MAX_LIGHTS; ++i) {
            if (i >= count) break;
            int type = int(u.lightPos[i].w + 0.5);
            vec3 L;
            float atten = 1.0;
            if (type == 0) {
                // SceneRenderer uploads unit directions for directional and spot lights.
                L = u.lightPos[i].xyz;
            } else {
                vec3 d = u.lightPos[i].xyz - v_world;
                float dist2 = max(dot(d, d), 1e-4);
                L = d * inversesqrt(dist2);
                float range = u.lightColor[i].w;
                // Queda do KHR_lights_punctual: 1/d² com janela suave no alcance.
                atten = 1.0 / dist2;
                if (range > 0.0) {
                    float r2 = dist2 / (range * range);
                    float w = clamp(1.0 - r2 * r2, 0.0, 1.0);
                    atten *= w * w;
                }
                if (type == 2) {
                    float cd = dot(-L, u.lightSpot[i].xyz);
                    float outer = u.lightSpot[i].w, inner = u.lightSpot2[i].x;
                    float t = clamp((cd - outer) / max(inner - outer, 1e-4), 0.0, 1.0);
                    atten *= t * t;
                }
            }
            if (atten <= 0.0) continue;
            float signedNdotL = dot(N, L);
            float NdotL = clamp(signedNdotL, 0.0, 1.0);
            float NcdotL = coated ? clamp(dot(Ng, L), 0.0, 1.0) : 0.0;
            float thru = 0.0;
            if (foliage) {
                float backLight = clamp(-signedNdotL, 0.0, 1.0);
                float glow = clamp(dot(-V, L), 0.0, 1.0);
                float glow2 = glow * glow;
                thru = backLight * (0.35 + 0.65 * glow2 * glow2 * glow2);
            }
            if (max(max(NdotL, NcdotL), thru) <= 0.0) continue;
            float sh = i == int(u.shadowParams.w + 0.5) ? shadow_factor(v_world, Ng, L) : 1.0;
            int localSlot = int(u.lightSpot2[i].z + 0.5) - 1;
            if (localSlot >= 0) sh = min(sh, local_shadow(localSlot, v_world, Ng));
            sh = mix(1.0, sh, u.lightSpot2[i].y);
            if (i == contactLight) sh = min(sh, ssao.g);
            // Um quarto da oclusão também na luz direta: sem isso, em cena escura
            // (quase só luz direta) os cantos não escurecem.
            vec3 incident = u.lightColor[i].rgb * (atten * sh);
            if (thru > 0.0) colorD += lambert * incident * thru;
            if (max(NdotL, NcdotL) <= 0.0) continue;
            vec3 H = L + V;
            H *= inversesqrt(max(dot(H, H), 1e-8));
            float VdotH = clamp(dot(V, H), 0.0, 1.0);
            float schlick = fresnel_weight(VdotH);
            float Fc = coated ? cc * (0.04 + 0.96 * schlick) : 0.0;
            if (NdotL > 0.0) {
                float NdotH = clamp(dot(N, H), 0.0, 1.0);
                vec3 F = mix(f0, vec3(f90), schlick);
                float specular = brushed
                    ? specular_anisotropic(H, L, finishT, finishB, NdotH, NdotL, NdotV, anisoAlpha, inverseAnisoAlpha, smithView)
                    : D_GGX(NdotH, a2) * 0.5 / max(NdotL * smithView + NdotV * smith_projection(NdotL, a2), 1e-5);
                vec3 baseLight = incident * (screenLight * (1.0 - Fc) * NdotL);
                colorD += (1.0 - F) * lambert * baseLight;
                colorS += F * specular * energyComp * baseLight;
            }
            if (NcdotL > 0.0) {
                // A película usa seu próprio cosseno. Um normal map voltado para o
                // outro lado não deve apagar o reflexo da superfície do verniz.
                float NcdotH = clamp(dot(Ng, H), 0.0, 1.0);
                colorS += incident * (screenLight * NcdotL * D_GGX(NcdotH, ccA2) * V_Kelemen(VdotH) * Fc);
            }
        }
    }

    // --- Ambiente --------------------------------------------------------------
    float ao = 1.0;
    if (has_tex(3)) ao = mix(1.0, texture(t_occlusion, uv_for(3)).r, u.mr.w);
    // 0.4.6: oclusão de tela (GTAO) — cantos, contatos e frestas escurecem a
    // luz ambiente por inteiro (na luz direta só um quarto, acima).
    ao = clamp(ao * ssao.r, 0.0, 1.0);
#ifdef AUREA_RT
    // 1.2.0 F2: o ambiente sai da SONDA (reflexo e GI traçados); sem sonda
    // (não deveria acontecer: o C++ volta ao pbr.frag), o céu analítico.
    vec3 rtFresnel = vec3(0.0);
    bool rtOn = u.rtProbe.w > 0.5;
    if (rtOn || environmentEnabled) {
        vec3 reflectionNormal = N;
        float reflectionRoughness = roughness;
        if (brushed) {
            vec3 projectedView = V - finishT * dot(finishT, V);
            float len2 = dot(projectedView, projectedView);
            if (len2 > 1e-8) {
                vec3 bent = projectedView * inversesqrt(len2);
                reflectionNormal = normalize(mix(N, bent, anisotropy * roughness));
            }
            reflectionRoughness *= sqrt(anisotropicAspect);
        }
        vec3 R = reflect(-V, reflectionNormal);
        float horizon = clamp(1.0 + dot(R, Ng), 0.0, 1.0);
        float specAO = specular_occlusion(NdotV, ao, roughness) * horizon * horizon;
        vec3 irradiance, radiance;
        vec2 brdf;
        vec3 origin = v_world;
        if (rtOn) {
            // A origem sai um pouco da superfície: o raio não acerta a si mesmo.
            // 1.2.4: pela distância até a sonda e pelo ângulo em que ela vê a
            // superfície (de lado, o erro da distância guardada cresce com
            // 1/cos e a costura das faces vira linha), com o teto de antes
            // (0,2% da caixa). De frente, a origem fica rente: sem a faixa
            // escura entre o objeto e o reflexo dele no chão.
            vec3 toProbe = u.rtProbe.xyz - v_world;
            float probeDist = length(toProbe);
            float facing = clamp(abs(dot(Ng, toProbe)) / max(probeDist, 1e-4), 0.05, 1.0);
            origin = v_world + Ng * min(0.002 * length(u.rtBoxMax.xyz - u.rtBoxMin.xyz),
                                        0.003 * probeDist / facing);
            float lod = rt_lod(reflectionRoughness);
            radiance = rt_trace(origin, R, int(u.rtParams.y + 0.5), 0.0, lod);
            // Força do GI: 0 = só a irradiância do céu (como sem traçado), 1 = a
            // luz que rebate de verdade (com a oclusão que a sonda vê), até 2.
            vec3 skyIrr = rt_sky_irradiance(N);
            irradiance = max(mix(skyIrr, rt_diffuse(origin, N, skyIrr), u.rtParams.x), vec3(0.0))
                       + rt_emitters(v_world, N) * u.rtParams.x;
            brdf = max(texture(t_brdf, vec2(NdotV, roughness)).rg, vec2(0.0));
        } else {
            irradiance = analytic_env(N, 1.0);
            radiance = analytic_env(R, reflectionRoughness);
            brdf = max(env_brdf_approx(NdotV, roughness), vec2(0.0));
        }
        vec3 singleScatter = clamp(f0 * brdf.x + f90 * brdf.y, 0.0, 1.0);
        float missingEnergy = clamp(1.0 - brdf.x - brdf.y, 0.0, 1.0);
        vec3 avgFresnel = mix(f0, vec3(f90), 1.0 / 21.0);
        vec3 bounce = missingEnergy * avgFresnel;
        vec3 multiScatter = singleScatter * bounce / max(1.0 - bounce, vec3(1e-3));
        multiScatter = min(multiScatter, 1.0 - singleScatter);
        vec3 specAmb = radiance * singleScatter * specAO + irradiance * multiScatter * ao;
        vec3 diffAmb = irradiance * diffuseColor * (1.0 - singleScatter - multiScatter) * ao;
        vec3 ccAmb = vec3(0.0);
        if (coated) {
            vec3 Rc = reflect(-V, Ng);
            vec2 brdfc = rtOn ? texture(t_brdf, vec2(NcdotV, ccRough)).rg : env_brdf_approx(NcdotV, ccRough);
            vec3 coatRadiance = rtOn ? rt_trace(origin, Rc, max(int(u.rtParams.y * 0.5 + 0.5), 4), 0.0,
                                                rt_lod(ccRough))
                                     : analytic_env(Rc, ccRough);
            float coatOcclusion = specular_occlusion(NcdotV, ao, ccRough);
            ccAmb = coatRadiance * (cc * max(0.04 * brdfc.x + brdfc.y, 0.0) * coatOcclusion);
        }
        // A sonda já traz a intensidade do ambiente (céu) e a luz direta (rebate).
        float envScale = rtOn ? 1.0 : u.envParams.x;
        colorD += diffAmb * (1.0 - ccFv) * envScale;
        colorS += (specAmb * (1.0 - ccFv) + ccAmb) * envScale;
        rtFresnel = singleScatter + multiScatter;
    }
#else
    if (environmentEnabled) {
        vec3 reflectionNormal = N;
        float reflectionRoughness = roughness;
        if (brushed) {
            // Plane of the wider GGX lobe. Bending the lookup direction keeps
            // directional reflections in a single filtered environment sample.
            vec3 projectedView = V - finishT * dot(finishT, V);
            float len2 = dot(projectedView, projectedView);
            if (len2 > 1e-8) {
                vec3 bent = projectedView * inversesqrt(len2);
                reflectionNormal = normalize(mix(N, bent, anisotropy * roughness));
            }
            reflectionRoughness *= sqrt(anisotropicAspect);
        }
        vec3 R = reflect(-V, reflectionNormal);
        // Um mapa de normal pode apontar o reflexo para dentro da própria malha.
        float horizon = clamp(1.0 + dot(R, Ng), 0.0, 1.0);
        float specAO = specular_occlusion(NdotV, ao, roughness) * horizon * horizon;
        vec3 irradiance = ibl ? texture(t_irradiance, env_dir(N)).rgb : analytic_env(N, 1.0);
        vec3 radiance = ibl ? sample_prefilter(R, reflectionRoughness) : analytic_env(R, reflectionRoughness);
        vec2 brdf = max(ibl ? dfg : env_brdf_approx(NdotV, roughness), vec2(0.0));
        // A LUT já integra o termo angular de Schlick. A reflectância do
        // material entra pelos extremos F0 e F90, também no múltiplo espalhamento.
        vec3 singleScatter = clamp(f0 * brdf.x + f90 * brdf.y, 0.0, 1.0);
        float missingEnergy = clamp(1.0 - brdf.x - brdf.y, 0.0, 1.0);
        vec3 avgFresnel = mix(f0, vec3(f90), 1.0 / 21.0);
        vec3 bounce = missingEnergy * avgFresnel;
        vec3 multiScatter = singleScatter * bounce / max(1.0 - bounce, vec3(1e-3));
        multiScatter = min(multiScatter, 1.0 - singleScatter);
        vec3 specAmb = radiance * singleScatter * specAO + irradiance * multiScatter * ao;
        vec3 diffAmb = irradiance * diffuseColor * (1.0 - singleScatter - multiScatter) * ao;
        vec3 ccAmb = vec3(0.0);
        if (coated) {
            vec3 Rc = reflect(-V, Ng);
            vec2 brdfc = ibl ? texture(t_brdf, vec2(NcdotV, ccRough)).rg : env_brdf_approx(NcdotV, ccRough);
            vec3 coatRadiance = ibl ? sample_prefilter(Rc, ccRough) : analytic_env(Rc, ccRough);
            float coatOcclusion = specular_occlusion(NcdotV, ao, ccRough);
            ccAmb = coatRadiance * (cc * max(0.04 * brdfc.x + brdfc.y, 0.0) * coatOcclusion);
        }
        // O verniz reflete por cima e tira da base o que ele mesmo reflete.
        colorD += diffAmb * (1.0 - ccFv) * u.envParams.x;
        colorS += (specAmb * (1.0 - ccFv) + ccAmb) * u.envParams.x;
    }
#endif
    // 0.5.2: luz ambiente das camadas (a "Ambiente" do AE): ilumina o difuso por
    // igual, de todo lado, sem sombra e sem brilho especular; a oclusão escurece.
    // Sem luz ambiente é zero e nada muda.
    colorD += diffuseColor * u.lightCount.yzw * (ao * (1.0 - ccFv));

    // --- Emissiva ----------------------------------------------------------------
    vec3 emissive = u.emissive.rgb;
    if (has_tex(4)) emissive *= texture(t_emissive, uv_for(4)).rgb;
    colorD += emissive;

    // Transparência física (pré-multiplicada): o difuso é coberto pelo alfa,
    // a luz REFLETIDA não — vidro transparente continua espelhando (antes o
    // especular era multiplicado pelo alfa e o vidro perdia o reflexo). A
    // transmissão abre o material para o que está atrás.
    float coverageAlpha = alpha * (1.0 - transmission);
    vec3 color = colorD * coverageAlpha + colorS;
#ifdef AUREA_RT
    // 1.2.0 F2: REFRAÇÃO (vidro, gelo, água). O raio entra desviado pelo IOR,
    // atravessa a espessura (rtParams2.w, mundo) e segue até o que está atrás
    // (traçado na sonda). Cor: a do material elevada ao caminho dentro dele
    // (Beer - mais grosso ou mais rasante = mais tingido). O que está atrás
    // entra AQUI, desviado: a parte transmitida deixa de ser transparente.
    if (rtOn && transmission > 0.0) {
        vec3 Tdir = refract(-V, N, 1.0 / max(u.clearcoat.z, 1.0));
        if (dot(Tdir, Tdir) < 1e-6) Tdir = reflect(-V, N);   // reflexão interna total
        Tdir = normalize(Tdir);
        float thickness = max(u.rtParams2.w, 1e-3);
        float path = thickness / clamp(dot(Tdir, -N), 0.2, 1.0);
        vec3 behind = rt_trace(v_world + Tdir * path, Tdir, int(u.rtParams.y + 0.5), 0.0,
                               rt_lod(roughness));
        vec3 tint = pow(max(base.rgb, vec3(1e-3)), vec3(path / thickness));
        color += behind * tint * (1.0 - clamp(rtFresnel, 0.0, 1.0)) * (transmission * alpha);
        coverageAlpha += transmission * alpha;
    }
#endif
    // Linear HDR: exposição DO OBJETO (ambiente próprio, v22) aqui; a do grupo,
    // o bloom e o tone map ficam no pós (SceneRenderer), depois do resolve.
    color *= u.cameraPos.w;
    float outAlpha = mode == 3 ? coverage : coverageAlpha;
    o_color = vec4(0.0, 0.0, 0.0, outAlpha);
    o_scene = vec4(aurea_hdr_encode(color), outAlpha);
}
