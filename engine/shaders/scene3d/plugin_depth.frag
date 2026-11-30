#version 450

#include "../common/bindings.glsl"

layout(location = 0) in vec2 v_uv;
layout(set = 0, binding = AUREA_TEX0) uniform sampler2D depth_a;
layout(set = 0, binding = AUREA_TEX1) uniform sampler2D depth_b;
layout(push_constant) uniform Params { vec4 options; } p;

void main() {
    ivec2 size = textureSize(depth_a, 0);
    bool half_res = p.options.x > 0.5;
    ivec2 output_size = half_res ? (size + 1) / 2 : size;
    ivec2 pixel = clamp(ivec2(v_uv * vec2(output_size)), ivec2(0), output_size - 1);
    if (!half_res) {
        gl_FragDepth = max(texelFetch(depth_a, pixel, 0).r, texelFetch(depth_b, pixel, 0).r);
        return;
    }
    ivec2 p0 = pixel * 2;
    ivec2 p1 = min(p0 + 1, size - 1);
    // Reverse-Z: keep the closest covered surface across the whole footprint.
    gl_FragDepth = max(max(texelFetch(depth_a, p0, 0).r, texelFetch(depth_a, p1, 0).r),
                       max(texelFetch(depth_a, ivec2(p0.x, p1.y), 0).r,
                           texelFetch(depth_a, ivec2(p1.x, p0.y), 0).r));
}
