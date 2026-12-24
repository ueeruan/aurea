#version 450
// =============================================================================
//  Aurea / shaders / effects / card_reference.frag
//
//  One face of a Card Dance / Card Wipe card: the layer (front) or the back
//  layer, lit like the native CAMLIGHT model: ambient + diffuse (N.L) and a
//  reflection highlight (R.V)^2 ^ (sharpness / 2) that can raise alpha.
//  The native shading works on straight, display-coded colour and clamps each
//  channel to 1; here the linear layer is coded, lit and decoded, and the output
//  is premultiplied, like every layer image.
// =============================================================================
#include "../common/bindings.glsl"
#include "../common/color.glsl"

layout(set = 0, binding = AUREA_TEX0) uniform sampler2D u_front;
layout(set = 0, binding = AUREA_TEX1) uniform sampler2D u_back;

layout(set = 0, binding = AUREA_PARAMS, std140) uniform Params {
    vec4 layer;
    vec4 region;
    vec4 inputMap;
    vec4 mode;
    vec4 camera[4];
    vec4 eye;
    vec4 light;
    vec4 ambient;
    vec4 diffuse;
    vec4 specular;
    vec4 wipe0;
    vec4 wipe1;
    vec4 wipe2;
    vec4 jitterPos;
    vec4 jitterPosSpeed;
    vec4 jitterRot;
    vec4 jitterRotSpeed;
    vec4 channel[8];
    vec4 order;
} p;

layout(location = 0) in vec2 v_uv;
layout(location = 1) in vec3 v_world;
layout(location = 2) flat in vec4 v_normal;
layout(location = 0) out vec4 o_color;

// Card edges cover part of a pixel. The native 8-bit pipeline mixes that part in
// display-coded colour, so half a card over nothing is half as bright ON SCREEN;
// averaged in linear light it came out much lighter and the fine grid lost its
// lines. The multisampled pass writes alpha + 3 on every covered sample (and
// nothing elsewhere), so the resolved alpha tells the coverage (quarters) apart
// from the alpha of the picture, which must not change.
vec4 edge_tone(vec4 s) {
    float coverage = s.a > 3.0005 ? 1.0 : s.a > 2.1 ? 0.75 : s.a > 1.2 ? 0.5 : s.a > 0.4 ? 0.25 : 0.0;
    if (coverage <= 0.0) return vec4(0.0);
    float tone = srgb_to_linear1(coverage) / coverage;
    return vec4(s.rgb, max(s.a - 3.0 * coverage, 0.0)) * tone;
}

void main() {
    if (p.mode.x > 1.5) {
        o_color = edge_tone(texelFetch(u_front, ivec2(gl_FragCoord.xy), 0));
        return;
    }
    const vec4 front = texture(u_front, v_uv);
    const vec4 other = texture(u_back, v_uv);
    const bool useOther = v_normal.w > 0.5 && p.mode.y > 1.5;
    const vec4 s = useOther ? other : front;
    float a = clamp(s.a, 0.0, 1.0);
    vec3 straight = a > 0.0 ? linear_to_srgb(s.rgb / a) : vec3(0.0);

    const vec3 N = normalize(v_normal.xyz);
    const vec3 L = p.light.w > 0.5 ? normalize(p.light.xyz - v_world) : p.light.xyz;
    const float ndl = dot(L, N);
    vec3 rgb;
    if (ndl <= 0.0) {
        rgb = straight * p.ambient.rgb;
    } else {
        rgb = (ndl * p.diffuse.rgb + p.ambient.rgb) * straight;
        if (p.ambient.w > 0.5) {
            const vec3 V = p.eye.xyz - v_world;
            const vec3 R = (ndl + ndl) * N - L;
            const float rv = dot(R, V);
            const float vv = dot(V, V);
            if (rv > 0.0 && vv > 0.0) {
                const float cos2 = clamp(rv * rv / vv, 0.0, 1.0);
                const float spec = pow(cos2, p.specular.w) * p.diffuse.w;
                if (spec <= 1.0) {
                    if (spec <= a) {
                        rgb += p.specular.rgb * (a > 0.0 ? spec / a : 0.0);
                    } else {
                        rgb = rgb * (a / spec) + p.specular.rgb;
                        a = spec;
                    }
                } else {
                    rgb = rgb * a + p.specular.rgb * spec;
                    a = 1.0;
                }
            }
        }
    }
    rgb = srgb_to_linear(clamp(rgb, vec3(0.0), vec3(1.0)));
    o_color = vec4(rgb * a, a);
    if (p.wipe2.w > 0.5) o_color = a > 0.001 ? vec4(o_color.rgb, a + 3.0) : vec4(0.0);
}
