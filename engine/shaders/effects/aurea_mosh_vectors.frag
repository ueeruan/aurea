#version 450
#include "../common/bindings.glsl"

layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 o_color;

layout(set = 0, binding = AUREA_TEX0) uniform sampler2D u_current;
layout(set = 0, binding = AUREA_TEX1) uniform sampler2D u_adjacent;
layout(set = 0, binding = AUREA_PARAMS, std140) uniform Params {
    vec4 adjacentMap;
    vec4 metric;
    vec4 controls;
} p;

vec3 signature(vec4 color) {
    return vec3(dot(color.rgb, vec3(0.2126, 0.7152, 0.0722)),
                0.3 * (color.r - color.b), color.a * mix(0.35, 0.7, p.controls.z));
}

bool outside(vec2 uv) {
    return any(lessThan(uv, vec2(0.0))) || any(greaterThan(uv, vec2(1.0)));
}

vec3 historical(vec2 uv) {
    vec2 q = uv * p.adjacentMap.xy + p.adjacentMap.zw;
    if (outside(q)) return vec3(0.0);
    return signature(textureLod(u_adjacent, q, 0.0));
}

float mismatch(vec2 center, vec2 a, vec2 b, vec3 c0, vec3 c1, vec3 c2) {
    vec3 delta = abs(c0 - historical(center)) +
                 abs(c1 - historical(center + a)) +
                 abs(c2 - historical(center + b));
    return dot(delta, vec3(1.0 / 3.0));
}

void main() {
    const vec4 stationary = vec4(0.5, 0.5, 0.0, 1.0);
    const vec2 pixel = p.metric.xy;
    const vec2 a = vec2(-0.9, -0.65) * p.metric.w * pixel;
    const vec2 b = vec2(0.85, 0.75) * p.metric.w * pixel;
    const vec4 center = textureLod(u_current, v_uv, 0.0);
    const vec3 c0 = signature(center);
    const vec3 c1 = outside(v_uv + a) ? vec3(0.0) : signature(textureLod(u_current, v_uv + a, 0.0));
    const vec3 c2 = outside(v_uv + b) ? vec3(0.0) : signature(textureLod(u_current, v_uv + b, 0.0));
    const float still = mismatch(v_uv, a, b, c0, c1, c2);
    if (still < 0.004 || (p.controls.z > 0.5 && center.a < 0.008)) {
        o_color = stationary;
        return;
    }

    // The bounded search runs once per block. Keep the zero vector as a
    // candidate and favor short, similarly good matches over noisy jumps.
    const float reach = p.metric.z;
    vec2 best = vec2(0.0);
    vec2 origin = vec2(0.0);
    float error = still;
    for (int i = 0; i < 20; ++i) {
        if (i == 8 || i == 16) origin = best;
        vec2 stepPx;
        if (i < 16) {
            const int lane = i % 8;
            const int cell = lane < 4 ? lane : lane + 1;
            stepPx = vec2(cell % 3 - 1, cell / 3 - 1) * (i < 8 ? 0.55 : 0.26);
        } else {
            // Small translations need one tighter axial search as well.
            const vec2 direction = i < 18 ? vec2(1.0, 0.0) : vec2(0.0, 1.0);
            stepPx = direction * (i % 2 == 0 ? -0.09 : 0.09);
        }
        const vec2 candidate = origin + stepPx * reach;
        float score = mismatch(v_uv + candidate * pixel, a, b, c0, c1, c2)
                    + 0.0025 * length(candidate) / reach;
        if (score < error) {
            best = candidate;
            error = score;
        }
    }

    const float speed = length(best);
    const float threshold = max(0.5, p.controls.x);
    const float acceptedSpeed = step(threshold, speed) * step(speed, p.controls.y);
    const float improvement = (still - error) / max(still, 0.012);
    const float reliability = smoothstep(0.07, 0.5, improvement)
                            * (1.0 - smoothstep(0.19, 0.48, error));
    const float motionFloor = mix(0.08, 0.013, p.controls.w);
    const float weight = acceptedSpeed * reliability * smoothstep(0.004, motionFloor, still);
    // UNORM-compatible encoding (including Metal, GLES and Vulkan).
    o_color = vec4(best * (0.5 / reach) + 0.5, weight, 1.0);
}
