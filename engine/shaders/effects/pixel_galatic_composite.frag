#version 450
#include "../common/bindings.glsl"

layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 o_color;
layout(set = 0, binding = AUREA_TEX0) uniform sampler2D u_source;
layout(set = 0, binding = AUREA_TEX1) uniform sampler2D u_trail;

layout(set = 0, binding = AUREA_PARAMS, std140) uniform Params {
    vec4 controls; // mix, motion mask preview
} p;

void main() {
    const vec4 trail = texture(u_trail, v_uv);
    if (p.controls.y > 0.5) {
        o_color = trail;
        return;
    }
    const vec4 source = texture(u_source, v_uv);
    o_color = mix(source, trail + source * (1.0 - trail.a), p.controls.x);
}
