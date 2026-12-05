#version 450
#include "../common/bindings.glsl"
#include "common.glsl"

layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 o_color;

layout(set = 0, binding = AUREA_TEX0) uniform sampler2D u_current;
layout(set = 0, binding = AUREA_TEX1) uniform sampler2D u_near;
layout(set = 0, binding = AUREA_TEX2) uniform sampler2D u_far;
layout(set = 0, binding = AUREA_TEX3) uniform sampler2D u_vectors;
layout(set = 0, binding = AUREA_PARAMS, std140) uniform Params {
    vec4 nearMap;
    vec4 farMap;
    vec4 metric;
    vec4 rotation;
    vec4 blend;
    vec4 color;
} p;

vec2 rotate_vector(vec2 v, vec2 basis) {
    return vec2(v.x * basis.x - v.y * basis.y, v.x * basis.y + v.y * basis.x);
}

vec4 trail(sampler2D frame, vec4 mapping, vec2 uv) {
    vec2 q = uv * mapping.xy + mapping.zw;
    if (any(lessThan(q, vec2(0.0))) || any(greaterThan(q, vec2(1.0)))) {
        if (p.color.y > 0.5) return vec4(0.0);
    }
    return texture(frame, q);
}

void main() {
    const vec4 current = texture(u_current, v_uv);
    const vec3 field = texture(u_vectors, v_uv).rgb;
    float coverage = field.z;
    if (p.color.y > 0.5) coverage *= smoothstep(0.005, 0.28, current.a);
    if (coverage <= 0.001) {
        o_color = current;
        return;
    }

    const vec2 velocity = (field.xy * 2.0 - 1.0) * p.metric.z;
    const vec2 axis = rotate_vector(velocity, p.rotation.xy);
    // Bound the smear to a fraction of the layer. This keeps large warps
    // coherent on either a portrait clip or a small layer in a composition.
    const float maxWarp = 0.22 / max(p.metric.x, p.metric.y);
    const float warpGate = p.color.z > 0.001 ? smoothstep(p.color.z, p.color.z + 0.15, coverage) : 1.0;
    const vec2 warp = axis * warpGate * min(1.0, maxWarp / max(length(axis) * p.blend.z, 0.001)) * p.metric.xy;
    const vec2 nearUv = v_uv + warp * p.blend.y;
    const vec2 farUv = v_uv + warp * p.blend.z;
    vec4 historical = trail(u_near, p.nearMap, nearUv);
    if (p.blend.w > 0.001) historical = mix(historical, trail(u_far, p.farMap, farUv), p.blend.w);

    const float chromatic = p.color.x;
    if (chromatic > 0.001 && historical.a > 0.001) {
        const vec2 split = rotate_vector(axis, p.rotation.zw) * p.metric.xy * chromatic * 1.4;
        const vec4 red = unpremultiply(trail(u_near, p.nearMap, nearUv + split));
        const vec4 blue = unpremultiply(trail(u_near, p.nearMap, nearUv - split));
        vec3 splitColor = unpremultiply(historical).rgb;
        splitColor.r = mix(splitColor.r, red.r, chromatic * red.a);
        splitColor.b = mix(splitColor.b, blue.b, chromatic * blue.a);
        historical.rgb = splitColor * historical.a;
    }
    o_color = mix(current, historical, p.blend.x * coverage);
}
