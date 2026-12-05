#version 450
#include "../common/bindings.glsl"

// A transform-only exposure samples one image throughout the shutter. The
// transforms are ordered by time, preserving the order of attachment blends.
layout(set = 0, binding = AUREA_PARAMS, std140) uniform MotionTransforms {
    mat4 clipFromSample[32];
} motion;

layout(push_constant) uniform Push {
    mat4 clipFromLayer;
    vec4 region;
    vec4 uvRect;
    vec4 params;
} pc;

layout(location = 0) out vec2 v_uv;

const vec2 kCorners[6] = vec2[6](
    vec2(0.0, 0.0), vec2(1.0, 0.0), vec2(0.0, 1.0),
    vec2(1.0, 0.0), vec2(1.0, 1.0), vec2(0.0, 1.0));

void main() {
    vec2 c = kCorners[gl_VertexIndex];
    vec2 layerPos = pc.region.xy + c * pc.region.zw;
    v_uv = pc.uvRect.xy + c * pc.uvRect.zw;
    gl_Position = motion.clipFromSample[gl_InstanceIndex] * vec4(layerPos, 0.0, 1.0);
}
