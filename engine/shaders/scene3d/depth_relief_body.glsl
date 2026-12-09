// =============================================================================
//  Aurea / shaders / scene3d / depth_relief_body.glsl
//
//  Relevo 3D (IA): a cor da camada no uv da malha. Camada que aceita luzes:
//  as luzes da composição pela normal do relevo (a conta do plane.frag). Sem
//  luz: a foto como está, com o "Sombreamento" opcional do próprio efeito.
// =============================================================================
#include "../common/bindings.glsl"

layout(push_constant) uniform Push {
    mat4 clipFromLayer;
    vec4 region;
    vec4 uvRect;
    vec4 params;
} pc;

#define PLANE_MAX_LIGHTS 8
layout(set = 0, binding = AUREA_PARAMS, std140) uniform ReliefBlock {
    mat4 worldFromLayer;
    vec4 cameraPos;
    vec4 ambient;
    vec4 lightCount;
    vec4 lightPos[PLANE_MAX_LIGHTS];
    vec4 lightColor[PLANE_MAX_LIGHTS];
    vec4 lightSpot[PLANE_MAX_LIGHTS];
    vec4 lightSpot2[PLANE_MAX_LIGHTS];
    vec4 src;
    vec4 layer;
    vec4 shape;
    vec4 grid;     // z = sombreamento
    vec4 eye;
} u;

layout(set = 0, binding = AUREA_TEX0) uniform sampler2D u_tex0;   // a camada (pré-multiplicada, linear)

layout(location = 0) in vec2 v_uv;
layout(location = 1) in vec3 v_world;
layout(location = 2) in vec3 v_normal;
layout(location = 3) flat in vec2 v_info;
layout(location = 4) in vec3 v_layerNormal;

layout(location = 0) out vec4 o_color;
layout(location = 1) out vec4 o_scene;

vec3 scene_light(vec3 P, vec3 N) {
    vec3 sum = u.ambient.rgb;
    int count = int(u.lightCount.x + 0.5);
    for (int i = 0; i < PLANE_MAX_LIGHTS; ++i) {
        if (i >= count) break;
        int type = int(u.lightPos[i].w + 0.5);
        vec3 L;
        float atten = 1.0;
        if (type == 0) {
            L = normalize(u.lightPos[i].xyz);
        } else {
            vec3 d = u.lightPos[i].xyz - P;
            float dist = max(length(d), 1e-3);
            L = d / dist;
            float range = u.lightColor[i].w;
            if (range > 0.0) {
                float r = dist / range;
                float w = clamp(1.0 - r * r * r * r, 0.0, 1.0);
                atten = w * w;
            }
            if (type == 2) {
                float cd = dot(-L, normalize(u.lightSpot[i].xyz));
                float outer = u.lightSpot[i].w, inner = u.lightSpot2[i].x;
                float t = clamp((cd - outer) / max(inner - outer, 1e-4), 0.0, 1.0);
                atten *= t * t;
            }
        }
        sum += u.lightColor[i].rgb * (max(dot(N, L), 0.0) * atten);
    }
    return sum;
}

void main() {
    vec4 c = texture(u_tex0, v_uv) * v_info.x;
    if (u.cameraPos.w > 0.5) {
        vec3 N = normalize(v_normal);
        if (dot(N, u.cameraPos.xyz - v_world) < 0.0) N = -N;
        c.rgb *= scene_light(v_world, N);
    } else if (u.grid.z > 0.0) {
        const vec3 L = normalize(vec3(0.35, -0.45, 1.0));
        const float diffuse = max(dot(normalize(v_layerNormal), L), 0.0);
        c.rgb *= mix(1.0, clamp(0.35 + 0.65 * diffuse / L.z, 0.0, 1.2), u.grid.z);
    }
    if (pc.params.y < 0.5) {
        if (c.a < 0.999) discard;
    } else {
        if (c.a <= 0.000001 || c.a >= 0.999) discard;
    }
#ifdef AUREA_SAMPLED_PLANE_DEPTH
    gl_FragDepth = gl_FragCoord.z;
#endif
    o_color = c;
    o_scene = vec4(0.0, 0.0, 0.0, c.a);
}
