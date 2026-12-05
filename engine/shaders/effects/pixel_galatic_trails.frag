#version 450
#include "../common/bindings.glsl"
#include "common.glsl"

layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 o_color;

layout(set = 0, binding = AUREA_TEX0) uniform sampler2D u_now;
layout(set = 0, binding = AUREA_TEX1) uniform sampler2D u_past0;
layout(set = 0, binding = AUREA_TEX2) uniform sampler2D u_past1;
layout(set = 0, binding = AUREA_TEX3) uniform sampler2D u_past2;
layout(set = 0, binding = AUREA_TEX4) uniform sampler2D u_past3;

layout(set = 0, binding = AUREA_PARAMS, std140) uniform Params {
    vec4 uvMap[4];   // map from the layer to each historical input
    vec4 sampleInfo[4];
    vec4 work;
    vec4 blocks;
    vec4 mask;
    vec4 grain;
    vec4 misc;
} p;

vec4 sample_layer(sampler2D image, vec2 uv) {
    if (any(lessThan(uv, vec2(0.0))) || any(greaterThan(uv, vec2(1.0)))) return vec4(0.0);
    return texture(image, uv);
}

vec4 over(vec4 front, vec4 back) {
    return front + back * (1.0 - front.a);
}

float motion(vec4 first, vec4 second) {
    // The square root retains sensitivity to motion in dark areas without
    // converting or unpremultiplying either input.
    vec3 d = abs(sqrt(clamp(first.rgb, 0.0, 1.0)) - sqrt(clamp(second.rgb, 0.0, 1.0)));
    float delta = max(max(d.r, max(d.g, d.b)), abs(first.a - second.a));
    return smoothstep(p.mask.x, p.mask.x + p.mask.y, delta);
}

vec3 noise_color(vec2 uv, float seed) {
    vec2 pixel = floor(uv * p.work.xy);
    float gray = aurea_hash3(pixel, uint(seed) + 6701u);
    float color = aurea_hash3(pixel, uint(seed) + 7207u);
    return mix(vec3(gray), vec3(gray, color, 1.0 - color), 0.34);
}

vec4 deposit(sampler2D past, vec4 uvMap, vec4 info, vec4 base, inout float mask) {
    const float age = info.x;
    const vec2 block = p.blocks.xy;
    // Each age layer starts from its own coarse block lattice. Keep the
    // within-block UV and move the entire block together.
    const vec2 address = v_uv - p.blocks.zw * age;
    const vec2 cell = floor(address / block);
    const uint ageGroup = uint(floor(age / 6.0));
    const vec2 random = vec2(aurea_hash3(cell, 311u + ageGroup), aurea_hash3(cell, 641u + ageGroup));
    const vec2 shuffle = (floor(random * 3.0) - 1.0) * block;
    const float displacement = mix(0.30, 1.10, min(age / 36.0, 1.0));
    const vec2 shifted = address + shuffle * displacement;
    const vec2 oldUv = shifted * uvMap.xy + uvMap.zw;

    vec4 old = sample_layer(past, oldUv);
    float movement = 1.0;
    if (p.mask.z > 0.5 || p.mask.w > 0.5 || (p.grain.z > 0.5 && (info.z > 0.0 || p.grain.x > 0.0))) {
        const vec4 oldAtCurrent = sample_layer(past, v_uv * uvMap.xy + uvMap.zw);
        const float local = motion(base, oldAtCurrent);
        const float displaced = motion(sample_layer(u_now, shifted), old);
        movement = max(local, displaced);
        mask = max(mask, movement);
    }
    const float coverage = info.y * (p.mask.z > 0.5 ? movement : 1.0);
    if (p.mask.w > 0.5 || coverage <= 0.0 || old.a <= 0.0) return vec4(0.0);

    if (p.misc.x > 0.0) {
        const vec2 chroma = vec2(p.work.z, p.work.w * 0.35) * p.misc.x * uvMap.xy;
        const vec4 red = sample_layer(past, oldUv + chroma);
        const vec4 blue = sample_layer(past, oldUv - chroma);
        const vec3 straight = unpremultiply(old).rgb;
        old.rgb = vec3(red.a > 0.0001 ? red.r / red.a : straight.r,
                       straight.g, blue.a > 0.0001 ? blue.b / blue.a : straight.b) * old.a;
    }
    if (info.z > 0.0) {
        const float amount = info.z * (p.grain.z > 0.5 ? movement : 1.0);
        old.rgb = mix(old.rgb, noise_color(shifted, info.w) * old.a, amount);
    }
    return old * coverage;
}

void main() {
    const vec4 base = texture(u_now, v_uv);
    float mask = 0.0;
    vec4 trail = vec4(0.0);
    if (p.misc.y > 0.5) trail = deposit(u_past0, p.uvMap[0], p.sampleInfo[0], base, mask);
    if (p.misc.y > 1.5) trail = over(deposit(u_past1, p.uvMap[1], p.sampleInfo[1], base, mask), trail);
    if (p.misc.y > 2.5) trail = over(deposit(u_past2, p.uvMap[2], p.sampleInfo[2], base, mask), trail);
    if (p.misc.y > 3.5) trail = over(deposit(u_past3, p.uvMap[3], p.sampleInfo[3], base, mask), trail);
    if (p.mask.w > 0.5) {
        o_color = vec4(vec3(mask), 1.0);
        return;
    }

    if (p.grain.x > 0.0) {
        const float coverage = p.grain.x * base.a * (p.grain.z > 0.5 ? mask : 1.0);
        const vec4 grains = vec4(noise_color(v_uv, p.grain.y) * coverage, coverage);
        trail = p.grain.w > 0.5 ? over(trail, grains) : over(grains, trail);
    }
    o_color = trail;
}
